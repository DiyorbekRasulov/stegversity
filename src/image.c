#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "fileio.h"
#include "image.h"
#include "utils.h"

/*
 * image.c
 *
 * file parsing lives here and nowhere else
 *
 * every number we read out of the header came from a file we
 * did not write, so all of it gets checked before it is used
 * to size an allocation or index into a buffer
 *
 * the parser works on a buffer rather than a file so the tests and
 * the fuzzer can hand it bytes directly, load_image and save_image
 * are the only parts that know about paths
 */

// the smallest header a bmp can have, 14 file header plus 40 info header
#define BMP_MIN_HEADER 54

// the file header in front of the info header is always this long
#define BMP_FILE_HEADER 14

// the oldest info header we accept, anything smaller is the os/2 one
// which stores width and height as 16 bit numbers
#define BMP_MIN_DIB 40

// offsets of the fields we care about inside the header
#define BMP_OFFSET_PIXELS 10
#define BMP_OFFSET_DIB_SIZE 14
#define BMP_OFFSET_WIDTH 18
#define BMP_OFFSET_HEIGHT 22
#define BMP_OFFSET_PLANES 26
#define BMP_OFFSET_BPP 28
#define BMP_OFFSET_COMPRESSION 30

// compression value for plain uncompressed pixels
#define BMP_BI_RGB 0

// refuse anything with a side longer than this, it is almost certainly junk
#define BMP_MAX_DIMENSION 65535u

/* works out how many bytes a row takes once padding is added */
static size_t row_stride_for(uint32_t width, uint32_t channels)
{
    size_t raw = (size_t)width * (size_t)channels;

    /* round up to the next multiple of four */
    return (raw + 3u) & ~(size_t)3u;
}

/* copies size bytes into a fresh allocation, null if malloc fails */
static uint8_t *copy_bytes(const uint8_t *source, size_t size)
{
    uint8_t *copy = malloc(size);

    if (copy != NULL)
    {
        memcpy(copy, source, size);
    }

    return copy;
}

StegStatus bmp_parse(const uint8_t *buffer, size_t size, Image **out_image)
{
    if (buffer == NULL || out_image == NULL)
    {
        return STEG_ERR_USAGE;
    }

    *out_image = NULL;

    if (size < BMP_MIN_HEADER)
    {
        return STEG_ERR_FORMAT;
    }

    /* verify this is actually a bmp file */
    if (buffer[0] != 'B' || buffer[1] != 'M')
    {
        return STEG_ERR_FORMAT;
    }

    /*
     * the info header says how big it is, and the fields below are only
     * at these offsets in the 40 byte one and the bigger ones that grew
     * out of it, the 12 byte os/2 header puts everything somewhere else
     */
    uint32_t dib_size = read_le32(&buffer[BMP_OFFSET_DIB_SIZE]);

    if (dib_size < BMP_MIN_DIB)
    {
        return STEG_ERR_FORMAT;
    }

    /*
     * where the pixels start is not always 54
     * extended info headers and colour profiles push it further out
     * so we keep whatever is in front of the pixels instead of
     * assuming a fixed size and losing the rest on save
     *
     * the header has to end before the pixels begin, written as a
     * subtraction so a huge dib size cannot wrap the sum round, and
     * since dib size is at least 40 this also means the offset is at
     * least 54
     */
    uint32_t pixel_offset = read_le32(&buffer[BMP_OFFSET_PIXELS]);

    if (pixel_offset < BMP_FILE_HEADER || dib_size > pixel_offset - BMP_FILE_HEADER)
    {
        return STEG_ERR_FORMAT;
    }

    if ((size_t)pixel_offset > size)
    {
        return STEG_ERR_FORMAT;
    }

    // the spec says planes is always one, anything else is a broken file
    if (read_le16(&buffer[BMP_OFFSET_PLANES]) != 1)
    {
        return STEG_ERR_FORMAT;
    }

    /* right now we only support 24 bit bmp files */
    if (read_le16(&buffer[BMP_OFFSET_BPP]) != 24)
    {
        return STEG_ERR_FORMAT;
    }

    /*
     * a compressed bmp stores run lengths instead of pixels, writing into
     * those bytes as if they were colours would wreck the image and the
     * payload would not survive anyway
     */
    if (read_le32(&buffer[BMP_OFFSET_COMPRESSION]) != BMP_BI_RGB)
    {
        return STEG_ERR_FORMAT;
    }

    /* width and height are signed, a negative height means top down */
    int32_t signed_width = (int32_t)read_le32(&buffer[BMP_OFFSET_WIDTH]);
    int32_t signed_height = (int32_t)read_le32(&buffer[BMP_OFFSET_HEIGHT]);

    if (signed_width <= 0 || signed_height == 0)
    {
        return STEG_ERR_FORMAT;
    }

    int top_down = 0;

    if (signed_height < 0)
    {
        top_down = 1;
    }

    uint32_t width = (uint32_t)signed_width;

    /*
     * negating the minimum int32 would overflow so it gets rejected
     * rather than wrapped round into a positive number
     */
    if (signed_height == INT32_MIN)
    {
        return STEG_ERR_FORMAT;
    }

    uint32_t height = (uint32_t)(signed_height < 0 ? -signed_height : signed_height);

    if (width > BMP_MAX_DIMENSION || height > BMP_MAX_DIMENSION)
    {
        return STEG_ERR_FORMAT;
    }

    /* 24 bit rgb means 3 colour channels */
    uint32_t channels = 3;

    size_t row_stride = row_stride_for(width, channels);

    /*
     * with the 65535 cap this cannot overflow on a 64 bit machine, but
     * a 32 bit size_t tops out at 4 gb and 65535 rows of 196608 bytes
     * is well past that
     */
    if (row_stride > SIZE_MAX / (size_t)height)
    {
        return STEG_ERR_FORMAT;
    }

    size_t data_size = row_stride * (size_t)height;

    /* the file has to actually be long enough to hold what it claims */
    if (data_size > size - (size_t)pixel_offset)
    {
        return STEG_ERR_FORMAT;
    }

    // a v5 header can put a colour profile here, dropping it would
    // also leave the file size at offset 2 wrong
    size_t trailer_size = size - (size_t)pixel_offset - data_size;

    StegStatus status = STEG_OK;

    // allocate memory for the image struct
    Image *image = calloc(1, sizeof(Image));

    if (image == NULL)
    {
        return STEG_ERR_MEMORY;
    }

    image->format = IMAGE_BMP;
    image->width = width;
    image->height = height;
    image->channels = channels;
    image->row_stride = row_stride;
    image->data_size = data_size;
    image->header_size = (size_t)pixel_offset;
    image->top_down = top_down;
    image->trailer_size = trailer_size;

    image->header = copy_bytes(buffer, image->header_size);
    image->data = copy_bytes(&buffer[pixel_offset], data_size);

    if (image->header == NULL || image->data == NULL)
    {
        status = STEG_ERR_MEMORY;
        goto cleanup;
    }

    if (trailer_size > 0)
    {
        image->trailer = copy_bytes(&buffer[(size_t)pixel_offset + data_size], trailer_size);

        if (image->trailer == NULL)
        {
            status = STEG_ERR_MEMORY;
            goto cleanup;
        }
    }

    *out_image = image;

    return STEG_OK;

cleanup:
    free_image(image);

    return status;
}

StegStatus bmp_serialize(const Image *image, uint8_t **out_buffer, size_t *out_size)
{
    if (image == NULL || out_buffer == NULL || out_size == NULL)
    {
        return STEG_ERR_USAGE;
    }

    *out_buffer = NULL;
    *out_size = 0;

    /*
     * a parsed image cannot get this big since all three parts came out
     * of one buffer, but an image built by hand could
     */
    if (image->data_size > SIZE_MAX - image->header_size ||
        image->trailer_size > SIZE_MAX - image->header_size - image->data_size)
    {
        return STEG_ERR_FORMAT;
    }

    size_t total = image->header_size + image->data_size + image->trailer_size;

    uint8_t *buffer = malloc(total);

    if (buffer == NULL)
    {
        return STEG_ERR_MEMORY;
    }

    /*
     * the header goes back exactly as it came in, so the file size at
     * offset 2 still matches because the trailer goes back too
     */
    memcpy(buffer, image->header, image->header_size);
    memcpy(&buffer[image->header_size], image->data, image->data_size);

    if (image->trailer_size > 0)
    {
        memcpy(&buffer[image->header_size + image->data_size], image->trailer, image->trailer_size);
    }

    *out_buffer = buffer;
    *out_size = total;

    return STEG_OK;
}

StegStatus image_parse(const uint8_t *buffer, size_t size, Image **out_image)
{
    // bmp_parse checks its own magic, so anything that is not a png goes there
    if (png_has_magic(buffer, size))
    {
        return png_parse(buffer, size, out_image);
    }

    return bmp_parse(buffer, size, out_image);
}

StegStatus image_serialize(const Image *image, uint8_t **out_buffer, size_t *out_size)
{
    if (image != NULL && image->format == IMAGE_PNG)
    {
        return png_serialize(image, out_buffer, out_size);
    }

    return bmp_serialize(image, out_buffer, out_size);
}

/* the pixel at row, column of the picture as the eye sees it, top row first, in rgb order */
static void pixel_rgb(const Image *image, size_t row, size_t column, uint8_t rgb[3])
{
    if (image->format == IMAGE_PNG)
    {
        memcpy(rgb, &image->data[row * image->row_stride + column * 3u], 3);
        return;
    }

    // bmp rows are bottom first unless the height was negative, and each pixel is blue green red
    size_t stored_row = image->top_down ? row : image->height - 1u - row;
    const uint8_t *bgr = &image->data[stored_row * image->row_stride + column * 3u];

    rgb[0] = bgr[2];
    rgb[1] = bgr[1];
    rgb[2] = bgr[0];
}

/* a plain bottom up bmp with a 54 byte header, the layout every reader understands */
static StegStatus make_bmp(const Image *source, Image *out)
{
    out->format = IMAGE_BMP;
    out->row_stride = row_stride_for(source->width, 3);
    out->data_size = out->row_stride * source->height;
    out->header_size = BMP_MIN_HEADER;
    out->header = calloc(BMP_MIN_HEADER, 1);
    out->data = calloc(out->data_size, 1);

    if (out->header == NULL || out->data == NULL)
    {
        return STEG_ERR_MEMORY;
    }

    /* the png side was capped at 64 mb of pixels, so every size here fits in 32 bits */
    uint8_t *header = out->header;

    header[0] = 'B';
    header[1] = 'M';
    write_le32(&header[2], (uint32_t)(BMP_MIN_HEADER + out->data_size));
    write_le32(&header[BMP_OFFSET_PIXELS], BMP_MIN_HEADER);
    write_le32(&header[BMP_OFFSET_DIB_SIZE], BMP_MIN_DIB);
    write_le32(&header[BMP_OFFSET_WIDTH], source->width);
    write_le32(&header[BMP_OFFSET_HEIGHT], source->height);
    write_le16(&header[BMP_OFFSET_PLANES], 1);
    write_le16(&header[BMP_OFFSET_BPP], 24);
    write_le32(&header[BMP_OFFSET_COMPRESSION], BMP_BI_RGB);
    write_le32(&header[34], (uint32_t)out->data_size);

    for (size_t row = 0; row < source->height; row++)
    {
        uint8_t *line = &out->data[(source->height - 1u - row) * out->row_stride];

        for (size_t column = 0; column < source->width; column++)
        {
            uint8_t rgb[3];

            pixel_rgb(source, row, column, rgb);
            line[column * 3u] = rgb[2];
            line[column * 3u + 1u] = rgb[1];
            line[column * 3u + 2u] = rgb[0];
        }
    }

    return STEG_OK;
}

/* an rgb png with no alpha, a bmp never has any */
static StegStatus make_png(const Image *source, Image *out)
{
    out->format = IMAGE_PNG;
    out->top_down = 1;
    out->row_stride = (size_t)source->width * 3u;
    out->data_size = out->row_stride * source->height;
    out->data = malloc(out->data_size);

    if (out->data == NULL)
    {
        return STEG_ERR_MEMORY;
    }

    for (size_t row = 0; row < source->height; row++)
    {
        for (size_t column = 0; column < source->width; column++)
        {
            pixel_rgb(source, row, column, &out->data[row * out->row_stride + column * 3u]);
        }
    }

    return STEG_OK;
}

StegStatus image_convert(const Image *image, ImageFormat format, Image **out_image)
{
    if (image == NULL || out_image == NULL)
    {
        return STEG_ERR_USAGE;
    }

    *out_image = NULL;

    Image *out = calloc(1, sizeof(Image));

    if (out == NULL)
    {
        return STEG_ERR_MEMORY;
    }

    out->width = image->width;
    out->height = image->height;
    out->channels = 3;

    // a png gets the same cap on decoded pixels here as png_parse gives one read from a file
    StegStatus status = STEG_OK;

    if (format == IMAGE_BMP)
    {
        status = make_bmp(image, out);
    }
    else if ((uint64_t)image->width * image->height * 4u > FILEIO_MAX_SIZE)
    {
        status = STEG_ERR_FORMAT;
    }
    else
    {
        status = make_png(image, out);
    }

    if (status != STEG_OK)
    {
        free_image(out);
        return status;
    }

    *out_image = out;

    return STEG_OK;
}

StegStatus load_image(const char *filename, Image **out_image)
{
    if (filename == NULL || out_image == NULL)
    {
        return STEG_ERR_USAGE;
    }

    *out_image = NULL;

    uint8_t *buffer = NULL;
    size_t size = 0;

    /* read_file already refuses anything over FILEIO_MAX_SIZE */
    StegStatus status = read_file(filename, &buffer, &size);

    if (status != STEG_OK)
    {
        return status;
    }

    status = image_parse(buffer, size, out_image);

    free(buffer);

    return status;
}

StegStatus save_image(const char *filename, const Image *image)
{
    if (filename == NULL || image == NULL)
    {
        return STEG_ERR_USAGE;
    }

    uint8_t *buffer = NULL;
    size_t size = 0;

    StegStatus status = image_serialize(image, &buffer, &size);

    if (status != STEG_OK)
    {
        return status;
    }

    status = write_file(filename, buffer, size);

    free(buffer);

    return status;
}

void free_image(Image *image)
{
    /* avoid freeing a null pointer */
    if (image == NULL)
    {
        return;
    }

    free(image->header);
    free(image->data);
    free(image->trailer);
    free(image->alpha);
    free(image->visible);

    /* then free the image struct itself */
    free(image);
}

size_t image_usable_bytes(const Image *image)
{
    if (image == NULL)
    {
        return 0;
    }

    if (image->visible != NULL)
    {
        return image->visible_count * 3u;
    }

    /* width times channels is the row without its padding on the end */
    return (size_t)image->width * (size_t)image->channels * (size_t)image->height;
}

uint8_t *image_byte_at(const Image *image, size_t index)
{
    /*
     * the encoder and decoder both check the range before calling this,
     * the assert is here to catch a future caller that forgets
     */
    assert(index < image_usable_bytes(image));

    // a png with transparent pixels skips them, its rows have no padding
    if (image->visible != NULL)
    {
        return &image->data[(size_t)image->visible[index / 3u] * 3u + index % 3u];
    }

    size_t bytes_per_row = (size_t)image->width * (size_t)image->channels;

    /* work out which row this index lands in and how far along it is */
    size_t row = index / bytes_per_row;
    size_t column = index % bytes_per_row;

    /* then skip past the padding of every row before it */
    return &image->data[row * image->row_stride + column];
}

void image_cursor_start(ImageCursor *cursor, const Image *image, size_t index)
{
    assert(index <= image_usable_bytes(image));

    cursor->image = image;
    cursor->index = index;
    cursor->row_bytes = (size_t)image->width * (size_t)image->channels;

    // the same split image_byte_at does, once instead of for every byte
    cursor->row_offset = cursor->row_bytes ? (index / cursor->row_bytes) * image->row_stride : 0;
    cursor->column = cursor->row_bytes ? index % cursor->row_bytes : 0;
}
