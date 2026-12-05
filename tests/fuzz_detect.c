#include <stddef.h>
#include <stdint.h>

#include "detect.h"
#include "image.h"

/*
 * fuzz_detect.c
 *
 * the same idea as fuzz_decode.c, pointed at steg detect, which exists
 * to be run on images nobody vouches for
 *
 * it is its own harness because detect reads every pixel several
 * times, so folding it into fuzz_decode would cut that harness to a
 * small fraction of the inputs per second it gets on its own
 *
 * built and run by make fuzz, it is not part of the normal tests
 */

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    Image *image = NULL;

    if (bmp_parse(data, size, &image) != STEG_OK)
    {
        return 0;
    }

    DetectReport report;
    double scan[DETECT_SCAN_STEPS];

    if (steg_detect(image, &report, scan) == STEG_OK)
    {
        (void)detect_verdict(&report);
    }

    free_image(image);

    return 0;
}
