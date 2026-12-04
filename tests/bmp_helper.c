#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bmp_helper.h"
#include "utils.h"

/*
 * bmp_helper.c
 *
 * the layout written here is the plain windows one
 *
 * offset size field
 * 0      2    the letters BM
 * 2      4    total file size
 * 6      4    reserved, zero
 * 10     4    where the pixels start
 * 14     4    info header size, 40
 * 18     4    width
 * 22     4    height, negative for top down
 * 26     2    planes, always 1
 * 28     2    bits per pixel, 24
 * 30     4    compression, 0 for none
 * 34     4    size of the pixel data
 * 38     4    horizontal resolution
 * 42     4    vertical resolution
 * 46     4    colours used
 * 50     4    important colours
 */

uint8_t *bmp_make(uint32_t width,
                  uint32_t height,
                  int top_down,
                  uint32_t pixel_offset,
                  size_t trailer_size,
                  size_t *out_size)
{
    if (out_size == NULL || pixel_offset < 54)
    {
        return NULL;
    }

    /*
     * tests only need small images, and at 4096 by 4096 the whole file
     * is about 50 mb so the casts to uint32_t below cannot cut it off
     */
    if (width > 4096u || height > 4096u || pixel_offset > 65535u || trailer_size > 65535u)
    {
        return NULL;
    }

    size_t row_bytes = (size_t)width * 3u;
    size_t row_stride = (row_bytes + 3u) & ~(size_t)3u;
    size_t data_size = row_stride * (size_t)height;
    size_t total = (size_t)pixel_offset + data_size + trailer_size;

    /* calloc so the padding at the end of every row starts as zero */
    uint8_t *file = calloc(total, 1);

    if (file == NULL)
    {
        return NULL;
    }

    int32_t stored_height = (int32_t)height;

    if (top_down)
    {
        stored_height = -stored_height;
    }

    file[0] = 'B';
    file[1] = 'M';
    write_le32(&file[2], (uint32_t)total);
    write_le32(&file[10], pixel_offset);
    write_le32(&file[14], 40);
    write_le32(&file[18], width);
    write_le32(&file[22], (uint32_t)stored_height);
    write_le16(&file[26], 1);
    write_le16(&file[28], 24);
    write_le32(&file[30], 0);
    write_le32(&file[34], (uint32_t)data_size);
    write_le32(&file[38], 2835);
    write_le32(&file[42], 2835);

    /* extra header bytes, a different pattern from the pixels */
    for (size_t i = 54; i < pixel_offset; i++)
    {
        file[i] = (uint8_t)(0xA0u + (i & 0x0Fu));
    }

    uint8_t *pixels = &file[pixel_offset];

    for (size_t row = 0; row < height; row++)
    {
        for (size_t column = 0; column < row_bytes; column++)
        {
            /* a mix of odd and even values so some low bits already match */
            pixels[row * row_stride + column] = (uint8_t)((row * 7u + column * 13u) & 0xFFu);
        }
    }

    uint8_t *trailer = &pixels[data_size];

    for (size_t i = 0; i < trailer_size; i++)
    {
        trailer[i] = (uint8_t)(0x5Au ^ (i & 0xFFu));
    }

    *out_size = total;

    return file;
}

int bmp_write_temp(const uint8_t *data, size_t size, char *path)
{
    if (data == NULL || path == NULL)
    {
        return -1;
    }

    snprintf(path, BMP_HELPER_PATH_SIZE, "/tmp/steg_test_XXXXXX");

    /* mkstemp picks a name nobody else has and opens it in one step */
    int fd = mkstemp(path);

    if (fd < 0)
    {
        return -1;
    }

    FILE *file = fdopen(fd, "wb");

    if (file == NULL)
    {
        close(fd);
        unlink(path);
        return -1;
    }

    if (size > 0 && fwrite(data, 1, size, file) != size)
    {
        fclose(file);
        unlink(path);
        return -1;
    }

    if (fclose(file) != 0)
    {
        unlink(path);
        return -1;
    }

    return 0;
}
