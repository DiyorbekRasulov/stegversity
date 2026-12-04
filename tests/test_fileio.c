#include <criterion/criterion.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bmp_helper.h"
#include "fileio.h"

/*
 * test_fileio.c
 *
 * the only code that touches the disk, so the failure paths get
 * tested here instead of being trusted
 */

Test(fileio, missing_file_is_an_io_error)
{
    uint8_t *data = NULL;
    size_t size = 0;

    cr_assert_eq(read_file("/tmp/steg_test_this_file_does_not_exist", &data, &size), STEG_ERR_IO);
    cr_assert_null(data);
}

Test(fileio, directory_is_an_io_error)
{
    uint8_t *data = NULL;
    size_t size = 0;

    /* fopen will open a directory, the regular file check has to catch it */
    cr_assert_eq(read_file("/tmp", &data, &size), STEG_ERR_IO);
    cr_assert_null(data);
}

Test(fileio, empty_file_reads_as_zero_bytes)
{
    char path[BMP_HELPER_PATH_SIZE];
    uint8_t *data = NULL;
    size_t size = 99;

    cr_assert_eq(bmp_write_temp((const uint8_t *)"", 0, path), 0);
    cr_assert_eq(read_file(path, &data, &size), STEG_OK);
    unlink(path);

    cr_assert_not_null(data);
    cr_assert_eq(size, 0);

    free(data);
}

Test(fileio, refuses_a_file_over_the_limit)
{
    char path[BMP_HELPER_PATH_SIZE];
    uint8_t *data = NULL;
    size_t size = 0;

    cr_assert_eq(bmp_write_temp((const uint8_t *)"", 0, path), 0);

    /* truncate makes a sparse file so this does not really write 64 mb */
    cr_assert_eq(truncate(path, (off_t)FILEIO_MAX_SIZE + 1), 0);

    cr_assert_eq(read_file(path, &data, &size), STEG_ERR_CAPACITY);
    unlink(path);

    cr_assert_null(data);
}

Test(fileio, write_then_read_gives_the_same_bytes)
{
    char path[BMP_HELPER_PATH_SIZE];
    char temp_path[BMP_HELPER_PATH_SIZE + 8];
    const uint8_t bytes[] = { 0x00, 0x0A, 0x0D, 0xFF, 0x1A };
    uint8_t *data = NULL;
    size_t size = 0;

    /* start from a file with other content so this also tests overwriting */
    cr_assert_eq(bmp_write_temp((const uint8_t *)"old content", 11, path), 0);
    cr_assert_eq(write_file(path, bytes, sizeof(bytes)), STEG_OK);
    cr_assert_eq(read_file(path, &data, &size), STEG_OK);

    cr_assert_eq(size, sizeof(bytes));
    cr_assert_eq(memcmp(data, bytes, size), 0);

    /* the temp file must have been renamed away, not left lying around */
    snprintf(temp_path, sizeof(temp_path), "%s.tmp", path);
    cr_assert_neq(access(temp_path, F_OK), 0);

    unlink(path);
    free(data);
}

Test(fileio, write_into_a_missing_folder_fails_cleanly)
{
    const uint8_t bytes[] = { 1, 2, 3 };

    cr_assert_eq(write_file("/tmp/steg_no_such_folder/out.bin", bytes, sizeof(bytes)), STEG_ERR_IO);
    cr_assert_neq(access("/tmp/steg_no_such_folder/out.bin.tmp", F_OK), 0);
}
