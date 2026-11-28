#ifndef BMP_HELPER_H
#define BMP_HELPER_H

#include <stddef.h>
#include <stdint.h>

/*
 * bmp_helper.h
 *
 * builds valid 24 bit bmp files in memory so the tests do not
 * depend on image files sitting in the repo
 *
 * pixel bytes follow a fixed pattern so a test can tell exactly
 * which bytes changed, padding bytes are always zero, and any extra
 * header bytes or trailer bytes get their own pattern so a test can
 * check they come back untouched
 */

/*
 * makes a bmp in a buffer the caller has to free
 *
 * pixel_offset must be at least 54, anything above that is filled
 * in as extra header bytes the way a v4 or v5 header would be
 *
 * width and height can be up to 4096, pixel_offset and trailer_size
 * up to 65535
 * returns null if malloc fails or an argument is out of range
 */
uint8_t *bmp_make(uint32_t width,
                  uint32_t height,
                  int top_down,
                  uint32_t pixel_offset,
                  size_t trailer_size,
                  size_t *out_size);

/*
 * writes a buffer to a fresh temp file and copies its name into path
 *
 * path needs room for at least BMP_HELPER_PATH_SIZE bytes
 * returns 0 on success and minus one on failure
 */
#define BMP_HELPER_PATH_SIZE 64

int bmp_write_temp(const uint8_t *data, size_t size, char *path);

#endif
