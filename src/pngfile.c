#include <png.h>
#include <stdlib.h>
#include <string.h>

#include "fileio.h"
#include "image.h"

/*
 * pngfile.c
 *
 * png goes through libpng's simplified api, which turns any 8 bit png,
 * palette and grey included, into plain rgb or rgba rows, the only
 * thing read by hand here is the length of each chunk, see chunks_fit
 *
 * the file is called pngfile.c because png.h is libpng's own header
 *
 * in memory a png image is laid out like this
 *
 *   data      rgb rows, top row first, width * 3 bytes each, no padding
 *   alpha     one byte per pixel when the file had an alpha channel
 *   visible   the pixels whose alpha is not 0, when some of them are 0
 *
 * only visible pixels hold samples, see image_byte_at, because many
 * editors and browsers throw away the colour of a fully transparent
 * pixel and anything hidden there would go with it
 */

// the same per side cap the bmp parser uses
#define PNG_MAX_DIMENSION 65535u

/*
 * a png small enough to load can still declare a huge image, so the
 * decoded size gets the same cap as a file on disk, which is also what
 * bounds the pixels of a bmp
 */
#define PNG_MAX_DECODED FILEIO_MAX_SIZE

static const uint8_t PNG_MAGIC[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };

int png_has_magic(const uint8_t *buffer, size_t size)
{
    return buffer != NULL && size >= sizeof(PNG_MAGIC) &&
           memcmp(buffer, PNG_MAGIC, sizeof(PNG_MAGIC)) == 0;
}

static uint32_t read_be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

/*
 * libpng reads from memory through a stream and does not know how many
 * bytes are left, so it allocates whatever length a chunk declares
 * before it notices the file is short, the fuzzer found a 1 kb png
 * whose text chunk made it ask for 2 gb
 *
 * walking the chunks first and refusing any that runs past the end of
 * the buffer keeps every allocation libpng makes for a chunk no bigger
 * than the file itself
 */
static int chunks_fit(const uint8_t *buffer, size_t size)
{
    size_t offset = sizeof(PNG_MAGIC);

    // each chunk is a 4 byte length, a 4 byte type, the data and a 4 byte crc
    while (size - offset >= 12)
    {
        uint32_t length = read_be32(buffer + offset);

        if (length > size - offset - 12)
        {
            return 0;
        }

        if (memcmp(buffer + offset + 4, "IEND", 4) == 0)
        {
            return 1;
        }

        offset += 12 + (size_t)length;
    }

    return 0;
}

int png_is_sixteen_bit(const uint8_t *buffer, size_t size)
{
    if (!png_has_magic(buffer, size) || !chunks_fit(buffer, size))
    {
        return 0;
    }

    png_image png;

    memset(&png, 0, sizeof(png));
    png.version = PNG_IMAGE_VERSION;

    int sixteen_bit = png_image_begin_read_from_memory(&png, buffer, size) &&
                      (png.format & PNG_FORMAT_FLAG_LINEAR) != 0;

    png_image_free(&png);

    return sixteen_bit;
}

/* lists the pixels whose alpha is not 0, or leaves visible null when that is every pixel */
static StegStatus find_visible(Image *image, size_t pixels)
{
    size_t count = 0;

    for (size_t i = 0; i < pixels; i++)
    {
        if (image->alpha[i] != 0)
        {
            count++;
        }
    }

    if (count == pixels)
    {
        return STEG_OK;
    }

    // one extra so an image with every pixel transparent still gets a real pointer
    image->visible = malloc((count + 1) * sizeof(*image->visible));

    if (image->visible == NULL)
    {
        return STEG_ERR_MEMORY;
    }

    size_t next = 0;

    for (size_t i = 0; i < pixels; i++)
    {
        if (image->alpha[i] != 0)
        {
            /* the dimension cap keeps every pixel index under 2^32 */
            image->visible[next++] = (uint32_t)i;
        }
    }

    image->visible_count = count;

    return STEG_OK;
}

StegStatus png_parse(const uint8_t *buffer, size_t size, Image **out_image)
{
    if (buffer == NULL || out_image == NULL)
    {
        return STEG_ERR_USAGE;
    }

    *out_image = NULL;

    if (!png_has_magic(buffer, size) || !chunks_fit(buffer, size))
    {
        return STEG_ERR_FORMAT;
    }

    png_image png;

    memset(&png, 0, sizeof(png));
    png.version = PNG_IMAGE_VERSION;

    // only the header chunks are read here, nothing has been decompressed yet
    if (!png_image_begin_read_from_memory(&png, buffer, size))
    {
        png_image_free(&png);
        return STEG_ERR_FORMAT;
    }

    /*
     * 16 bits per channel would have to be cut down to 8 to fit this
     * layout, and writing it back that way would quietly change every
     * pixel of the carrier, so it is refused instead
     */
    int sixteen_bit = (png.format & PNG_FORMAT_FLAG_LINEAR) != 0;
    int has_alpha = (png.format & PNG_FORMAT_FLAG_ALPHA) != 0;
    uint32_t width = png.width;
    uint32_t height = png.height;

    /* every limit is checked before finish_read is allowed to allocate or inflate anything */
    if (sixteen_bit || width == 0 || height == 0 ||
        width > PNG_MAX_DIMENSION || height > PNG_MAX_DIMENSION ||
        (uint64_t)width * height * 4u > PNG_MAX_DECODED)
    {
        png_image_free(&png);
        return STEG_ERR_FORMAT;
    }

    size_t pixels = (size_t)width * height;
    size_t in_channels = has_alpha ? 4u : 3u;
    uint8_t *rows = NULL;
    Image *image = NULL;
    StegStatus status = STEG_OK;

    // grey and palette files come out as rgb, anything with transparency as rgba
    png.format = has_alpha ? PNG_FORMAT_RGBA : PNG_FORMAT_RGB;
    rows = malloc(pixels * in_channels);

    if (rows == NULL)
    {
        png_image_free(&png);
        return STEG_ERR_MEMORY;
    }

    /* a bad crc, a truncated stream or a broken zlib block all fail here */
    if (!png_image_finish_read(&png, NULL, rows, 0, NULL))
    {
        png_image_free(&png);
        status = STEG_ERR_FORMAT;
        goto cleanup;
    }

    image = calloc(1, sizeof(Image));

    if (image == NULL)
    {
        status = STEG_ERR_MEMORY;
        goto cleanup;
    }

    image->format = IMAGE_PNG;
    image->width = width;
    image->height = height;
    image->channels = 3;
    image->row_stride = (size_t)width * 3u;
    image->data_size = pixels * 3u;
    image->top_down = 1;
    image->data = malloc(image->data_size);

    if (image->data == NULL)
    {
        status = STEG_ERR_MEMORY;
        goto cleanup;
    }

    if (has_alpha)
    {
        image->alpha = malloc(pixels);

        if (image->alpha == NULL)
        {
            status = STEG_ERR_MEMORY;
            goto cleanup;
        }

        for (size_t i = 0; i < pixels; i++)
        {
            memcpy(&image->data[i * 3u], &rows[i * 4u], 3);
            image->alpha[i] = rows[i * 4u + 3u];
        }

        status = find_visible(image, pixels);
    }
    else
    {
        memcpy(image->data, rows, image->data_size);
    }

    if (status == STEG_OK)
    {
        *out_image = image;
        image = NULL;
    }

cleanup:
    free_image(image);
    free(rows);

    return status;
}

StegStatus png_serialize(const Image *image, uint8_t **out_buffer, size_t *out_size)
{
    if (image == NULL || out_buffer == NULL || out_size == NULL)
    {
        return STEG_ERR_USAGE;
    }

    *out_buffer = NULL;
    *out_size = 0;

    size_t pixels = (size_t)image->width * image->height;
    size_t out_channels = image->alpha != NULL ? 4u : 3u;
    const uint8_t *rows = image->data;
    uint8_t *joined = NULL;
    uint8_t *buffer = NULL;
    StegStatus status = STEG_OK;

    // the alpha bytes go back between the colours they came from
    if (image->alpha != NULL)
    {
        joined = malloc(pixels * 4u);

        if (joined == NULL)
        {
            return STEG_ERR_MEMORY;
        }

        for (size_t i = 0; i < pixels; i++)
        {
            memcpy(&joined[i * 4u], &image->data[i * 3u], 3);
            joined[i * 4u + 3u] = image->alpha[i];
        }

        rows = joined;
    }

    png_image png;

    memset(&png, 0, sizeof(png));
    png.version = PNG_IMAGE_VERSION;
    png.width = image->width;
    png.height = image->height;
    png.format = out_channels == 4u ? PNG_FORMAT_RGBA : PNG_FORMAT_RGB;

    /*
     * the first call only works out the size, a png can come out bigger
     * than its pixels when they do not compress
     */
    png_alloc_size_t size = 0;

    if (!png_image_write_get_memory_size(png, size, 0, rows, 0, NULL))
    {
        status = STEG_ERR_FORMAT;
        goto cleanup;
    }

    buffer = malloc(size);

    if (buffer == NULL)
    {
        status = STEG_ERR_MEMORY;
        goto cleanup;
    }

    if (!png_image_write_to_memory(&png, buffer, &size, 0, rows, 0, NULL))
    {
        status = STEG_ERR_FORMAT;
        goto cleanup;
    }

    *out_buffer = buffer;
    *out_size = (size_t)size;
    buffer = NULL;

cleanup:
    png_image_free(&png);
    free(buffer);
    free(joined);

    return status;
}
