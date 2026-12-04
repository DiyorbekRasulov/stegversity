#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bmp_helper.h"
#include "fileio.h"
#include "steg.h"

/*
 * make_bmp.c
 *
 * writes one of the helper bmps to disk so the cli test script has
 * a carrier to work with without needing python or an image editor
 *
 * usage: make_bmp width height output.bmp [stored_name]
 *
 * with a stored name it also hides a small payload under that name,
 * going straight through steg_encode, which takes any name it is
 * given, this is how the script builds an image that tries to write
 * to ../evil, something the steg cli itself will never store
 */

int main(int argc, char *argv[])
{
    if (argc != 4 && argc != 5)
    {
        fprintf(stderr, "usage: make_bmp width height output.bmp [stored_name]\n");
        return 1;
    }

    unsigned long width = strtoul(argv[1], NULL, 10);
    unsigned long height = strtoul(argv[2], NULL, 10);

    // bmp_make refuses anything over 4096 itself, this just keeps the casts honest
    if (width == 0 || height == 0 || width > 4096 || height > 4096)
    {
        fprintf(stderr, "make_bmp: width and height have to be 1 to 4096\n");
        return 1;
    }

    size_t size = 0;
    uint8_t *file = bmp_make((uint32_t)width, (uint32_t)height, 0, 54, 0, &size);

    if (file == NULL)
    {
        fprintf(stderr, "make_bmp: could not build the image\n");
        return 1;
    }

    StegStatus status = STEG_OK;

    if (argc == 5)
    {
        const char *payload = "this should never be written";
        uint8_t *encoded = NULL;
        size_t encoded_size = 0;

        status = steg_encode(file, size, (const uint8_t *)payload, strlen(payload),
                             PAYLOAD_FILE, argv[4], &encoded, &encoded_size);

        if (status == STEG_OK)
        {
            status = write_file(argv[3], encoded, encoded_size);
        }

        free(encoded);
    }
    else
    {
        status = write_file(argv[3], file, size);
    }

    free(file);

    if (status != STEG_OK)
    {
        fprintf(stderr, "make_bmp: %s\n", steg_status_string(status));
        return 1;
    }

    return 0;
}
