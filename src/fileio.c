#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "fileio.h"

/*
 * fileio.c
 *
 * generic binary file helpers, they do not know or care what the
 * bytes mean
 */

StegStatus read_file(const char *filename, uint8_t **out_data, size_t *out_size)
{
    if (filename == NULL || out_data == NULL || out_size == NULL)
    {
        return STEG_ERR_USAGE;
    }

    *out_data = NULL;
    *out_size = 0;

    StegStatus status = STEG_OK;
    uint8_t *buffer = NULL;

    FILE *file = fopen(filename, "rb");

    if (file == NULL)
    {
        return STEG_ERR_IO;
    }

    /*
     * fopen is happy to open a directory or something like /proc, where
     * the size we work out below is either nonsense or zero, so anything
     * that is not a plain file gets turned away here
     */
    struct stat info;

    if (fstat(fileno(file), &info) != 0 || !S_ISREG(info.st_mode))
    {
        status = STEG_ERR_IO;
        goto cleanup;
    }

    /* jump to the end to find out how big this is */
    if (fseek(file, 0, SEEK_END) != 0)
    {
        status = STEG_ERR_IO;
        goto cleanup;
    }

    long end = ftell(file);

    if (end < 0 || fseek(file, 0, SEEK_SET) != 0)
    {
        status = STEG_ERR_IO;
        goto cleanup;
    }

    size_t size = (size_t)end;

    /* refuse anything silly before we hand the number to malloc */
    if (size > FILEIO_MAX_SIZE)
    {
        status = STEG_ERR_CAPACITY;
        goto cleanup;
    }

    /*
     * ask for one extra byte so an empty file still gets a real
     * pointer back rather than whatever malloc of zero decides to do
     */
    buffer = malloc(size + 1);

    if (buffer == NULL)
    {
        status = STEG_ERR_MEMORY;
        goto cleanup;
    }

    if (size > 0 && fread(buffer, 1, size, file) != size)
    {
        status = STEG_ERR_IO;
        goto cleanup;
    }

    *out_data = buffer;
    *out_size = size;

    /* the caller owns the buffer now so cleanup must not free it */
    buffer = NULL;

cleanup:
    free(buffer);
    fclose(file);

    return status;
}

StegStatus write_file(const char *filename, const uint8_t *data, size_t size)
{
    if (filename == NULL || (data == NULL && size > 0))
    {
        return STEG_ERR_USAGE;
    }

    StegStatus status = STEG_OK;
    FILE *file = NULL;

    /*
     * everything goes into name.tmp first and only gets renamed over the
     * real name once it has all been written and closed, so a full disk halfway through
     * cannot leave half a file behind, and saving over the file we read
     * from cannot destroy it before the new one is complete
     */
    size_t name_length = strlen(filename);
    char *temp_name = malloc(name_length + sizeof(".tmp"));

    if (temp_name == NULL)
    {
        return STEG_ERR_MEMORY;
    }

    memcpy(temp_name, filename, name_length);
    memcpy(&temp_name[name_length], ".tmp", sizeof(".tmp"));

    file = fopen(temp_name, "wb");

    if (file == NULL)
    {
        status = STEG_ERR_IO;
        goto cleanup;
    }

    /* a short write is a failure, not something to shrug at */
    if (size > 0 && fwrite(data, 1, size, file) != size)
    {
        status = STEG_ERR_IO;
        goto cleanup;
    }

    /* closing can fail too, that is when buffered data actually lands */
    int closed = fclose(file);
    file = NULL;

    if (closed != 0)
    {
        status = STEG_ERR_IO;
        goto cleanup;
    }

    // on posix rename swaps the new file in over the old one in one step
    if (rename(temp_name, filename) != 0)
    {
        status = STEG_ERR_IO;
        goto cleanup;
    }

cleanup:
    if (file != NULL)
    {
        fclose(file);
    }

    if (status != STEG_OK)
    {
        remove(temp_name);
    }

    free(temp_name);

    return status;
}

StegStatus write_new_file(const char *filename, const uint8_t *data, size_t size)
{
    if (filename == NULL || (data == NULL && size > 0))
    {
        return STEG_ERR_USAGE;
    }

    /*
     * the x on the end is c11 exclusive mode, fopen fails if the file
     * already exists instead of truncating it, and the check and the
     * create happen as one step so nothing can sneak in between
     */
    FILE *file = fopen(filename, "wbx");

    if (file == NULL)
    {
        return STEG_ERR_IO;
    }

    StegStatus status = STEG_OK;

    if (size > 0 && fwrite(data, 1, size, file) != size)
    {
        status = STEG_ERR_IO;
    }

    if (fclose(file) != 0)
    {
        status = STEG_ERR_IO;
    }

    // we created it, so a half written one is ours to clean up
    if (status != STEG_OK)
    {
        remove(filename);
    }

    return status;
}
