#ifndef IMAGE_H
#define IMAGE_H

#include <stddef.h>
#include <stdint.h>

#include "status.h"

/*
 * image.h
 *
 * everything to do with getting a carrier image off disk and back
 * again, the rest of the engine only ever sees samples, through
 * image_usable_bytes and image_byte_at, and never the file format
 *
 * two formats so far, 24 bit bmp, which is kept byte for byte, and 8
 * bit png, which is decoded to rgb or rgba and encoded again on the
 * way out, see pngfile.c
 *
 * a bmp is a header followed by rows of pixels
 * the header tells us where the pixels start, how wide the
 * image is, and how many bits each pixel uses
 *
 * the part that trips people up is that every row is padded
 * out to a multiple of four bytes, so the number of bytes in
 * a row is not just width times three
 */

typedef enum
{
    IMAGE_BMP,
    IMAGE_PNG

} ImageFormat;

typedef struct
{
    // which file format it came from, and so goes back out as
    ImageFormat format;

    // the whole header exactly as it appeared in the file
    // this is not always 54 bytes so we allocate it
    uint8_t *header;

    // how many bytes of header there are before the pixels
    size_t header_size;

    // raw pixel bytes get stored here
    uint8_t *data;

    // image dimensions in pixels
    uint32_t width;
    uint32_t height;

    // usually 3 for rgb
    uint32_t channels;

    // bytes in one row including the padding at the end of it
    size_t row_stride;

    // total size of pixel data
    size_t data_size;

    // bmp stores rows bottom to top unless the height was negative
    int top_down;

    // anything stored after the pixel array, a v5 header can put
    // a colour profile here, null when there is nothing
    uint8_t *trailer;

    size_t trailer_size;

    // png only, one alpha byte per pixel, null when the file had no alpha channel
    uint8_t *alpha;

    /*
     * png only, the pixels whose alpha is not 0, in order, which are the
     * only ones that hold samples, null when that is every pixel
     */
    uint32_t *visible;
    size_t visible_count;

} Image;

/*
 * builds an image out of a whole file already in memory, picking the
 * format from its first bytes, never from a file name
 *
 * anything that is not a format this knows is STEG_ERR_FORMAT
 */
StegStatus image_parse(const uint8_t *buffer, size_t size, Image **out_image);

// turns an image back into a file in the format it was parsed from
StegStatus image_serialize(const Image *image, uint8_t **out_buffer, size_t *out_size);

/*
 * builds an image out of a whole bmp file that is already in memory
 *
 * the image gets its own copies of everything so the caller can
 * free buffer straight after
 */
StegStatus bmp_parse(const uint8_t *buffer, size_t size, Image **out_image);

/*
 * turns an image back into the bytes of a bmp file
 *
 * header, pixels and trailer go out in the same order they came in
 * so the only bytes that differ from the original are the ones the
 * encoder changed, the caller frees the buffer that comes back
 */
StegStatus bmp_serialize(const Image *image, uint8_t **out_buffer, size_t *out_size);

/*
 * a copy of image in the other format, so a png carrier can be written
 * out as a bmp or the other way round, the caller frees it
 *
 * a bmp has no alpha, so a png's transparency is dropped and every
 * pixel holds samples in the copy
 */
StegStatus image_convert(const Image *image, ImageFormat format, Image **out_image);

// whether buffer starts with the 8 byte png signature
int png_has_magic(const uint8_t *buffer, size_t size);

// whether buffer is a png with 16 bits per channel, which png_parse refuses
int png_is_sixteen_bit(const uint8_t *buffer, size_t size);

/*
 * builds an image out of a whole png file in memory, 8 bits per channel
 * only, palette and grey files come out as rgb
 *
 * width, height and the decoded size are checked before anything is
 * decompressed, so a small file cannot ask for a huge allocation
 */
StegStatus png_parse(const uint8_t *buffer, size_t size, Image **out_image);

/*
 * turns an image from png_parse back into a png, rgb or rgba, not
 * interlaced, with none of the original's text, exif or colour
 * profile chunks
 */
StegStatus png_serialize(const Image *image, uint8_t **out_buffer, size_t *out_size);

// reads an image off disk, a thin wrapper round read_file and image_parse
StegStatus load_image(const char *filename, Image **out_image);

// writes an image to disk, a thin wrapper round image_serialize and write_file
StegStatus save_image(const char *filename, const Image *image);

// frees all allocated image memory
void free_image(Image *image);

/*
 * how many pixel bytes we are actually willing to touch
 *
 * the padding bytes at the end of each bmp row are skipped because
 * other programs are allowed to rewrite them, so anything we hid in
 * there could quietly disappear, the same goes for png alpha bytes
 * and the colour of fully transparent png pixels
 */
size_t image_usable_bytes(const Image *image);

// hands back a pointer to usable byte number index
// index has to be below image_usable_bytes
uint8_t *image_byte_at(const Image *image, size_t index);

/*
 * walks usable bytes in order without the division image_byte_at does
 * for every one, the plain encoder and decoder go through this, it was
 * the hottest part of encode in the profile in docs/BENCHMARKS.md
 *
 * the caller checks the range first, the same as with image_byte_at
 */
typedef struct
{
    const Image *image;
    size_t index;

    // where the current row starts in data and how far along it we are
    size_t row_offset;
    size_t column;
    size_t row_bytes;

} ImageCursor;

// puts the cursor on usable byte number index, which can be image_usable_bytes for an empty walk
void image_cursor_start(ImageCursor *cursor, const Image *image, size_t index);

// the byte under the cursor, then moves it on by one
static inline uint8_t *image_cursor_next(ImageCursor *cursor)
{
    uint8_t *byte;

    // a png with transparent pixels has no rows to walk, its list decides
    if (cursor->image->visible != NULL)
    {
        byte = image_byte_at(cursor->image, cursor->index);
    }
    else
    {
        byte = &cursor->image->data[cursor->row_offset + cursor->column];

        if (++cursor->column == cursor->row_bytes)
        {
            cursor->column = 0;
            cursor->row_offset += cursor->image->row_stride;
        }
    }

    cursor->index++;

    return byte;
}

#endif
