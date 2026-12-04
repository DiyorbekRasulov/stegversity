#include <criterion/criterion.h>
#include <stdlib.h>
#include <string.h>

#include "format.h"
#include "utils.h"

/*
 * test_format.c
 *
 * the payload header, built by format_serialize and read back by
 * format_parse_header
 */

/* builds a valid fixed header for a payload of the given length */
static void make_header(uint8_t *buffer, uint64_t length)
{
    FormatHeader header;
    memset(&header, 0, sizeof(header));

    header.version = FORMAT_VERSION;
    header.payload_type = PAYLOAD_RAW;

    uint8_t *blob = NULL;
    size_t blob_size = 0;

    cr_assert_eq(format_serialize(&header, NULL, 0, &blob, &blob_size), STEG_OK);
    cr_assert_eq(blob_size, FORMAT_HEADER_SIZE);

    memcpy(buffer, blob, FORMAT_HEADER_SIZE);
    write_le64(&buffer[8], length);

    free(blob);
}

/* parses a buffer with a generous limit and returns the status */
static StegStatus parse(const uint8_t *buffer)
{
    FormatHeader parsed;

    return format_parse_header(buffer, FORMAT_HEADER_SIZE, 1000, &parsed);
}

Test(format, header_round_trip)
{
    FormatHeader header;
    memset(&header, 0, sizeof(header));

    header.version = FORMAT_VERSION;
    header.flags = FORMAT_FLAG_ENCRYPTED;
    header.payload_type = PAYLOAD_FILE;
    header.name_length = 3;
    memcpy(header.name, "a.b", 3);

    const uint8_t payload[] = { 9, 8, 7 };
    uint8_t *blob = NULL;
    size_t blob_size = 0;

    cr_assert_eq(format_serialize(&header, payload, 3, &blob, &blob_size), STEG_OK);
    cr_assert_eq(blob_size, FORMAT_HEADER_SIZE + 3 + 3);
    cr_assert_eq(memcmp(blob, "STEG", 4), 0);
    cr_assert_eq(memcmp(&blob[FORMAT_HEADER_SIZE], "a.b", 3), 0);
    cr_assert_eq(memcmp(&blob[FORMAT_HEADER_SIZE + 3], payload, 3), 0);

    FormatHeader parsed;

    cr_assert_eq(format_parse_header(blob, blob_size, 1000, &parsed), STEG_OK);
    cr_assert_eq(parsed.version, FORMAT_VERSION);
    cr_assert_eq(parsed.flags, FORMAT_FLAG_ENCRYPTED);
    cr_assert_eq(parsed.payload_type, PAYLOAD_FILE);
    cr_assert_eq(parsed.payload_length, 3);
    cr_assert_eq(parsed.name_length, 3);
    cr_assert_eq(parsed.crc, crc32_compute(payload, 3));

    free(blob);
}

Test(format, limit_counts_the_header_and_name)
{
    uint8_t buffer[FORMAT_HEADER_SIZE];
    FormatHeader parsed;

    /* a carrier that holds 100 bytes has 78 left once the header is in */
    make_header(buffer, 78);
    cr_assert_eq(format_parse_header(buffer, sizeof(buffer), 100, &parsed), STEG_OK);

    make_header(buffer, 79);
    cr_assert_eq(format_parse_header(buffer, sizeof(buffer), 100, &parsed), STEG_ERR_FORMAT);

    /* a 10 byte name takes 10 more off */
    make_header(buffer, 68);
    write_le16(&buffer[20], 10);
    cr_assert_eq(format_parse_header(buffer, sizeof(buffer), 100, &parsed), STEG_OK);

    make_header(buffer, 69);
    write_le16(&buffer[20], 10);
    cr_assert_eq(format_parse_header(buffer, sizeof(buffer), 100, &parsed), STEG_ERR_FORMAT);

    /* a carrier too small for the header itself holds nothing */
    make_header(buffer, 0);
    cr_assert_eq(format_parse_header(buffer, sizeof(buffer), 21, &parsed), STEG_ERR_FORMAT);
    cr_assert_eq(format_parse_header(buffer, sizeof(buffer), 22, &parsed), STEG_OK);
}

Test(format, huge_length_is_rejected)
{
    uint8_t buffer[FORMAT_HEADER_SIZE];

    make_header(buffer, UINT64_MAX);
    cr_assert_eq(parse(buffer), STEG_ERR_FORMAT);
}

Test(format, rejects_reserved_flag_bits)
{
    uint8_t buffer[FORMAT_HEADER_SIZE];

    for (int bit = 2; bit < 8; bit++)
    {
        make_header(buffer, 0);
        buffer[5] = (uint8_t)(1u << bit);

        cr_assert_eq(parse(buffer), STEG_ERR_FORMAT, "flag bit %d got through", bit);
    }
}

Test(format, rejects_the_compressed_flag)
{
    uint8_t buffer[FORMAT_HEADER_SIZE];

    make_header(buffer, 0);
    buffer[5] = FORMAT_FLAG_COMPRESSED;

    cr_assert_eq(parse(buffer), STEG_ERR_FORMAT);
}

Test(format, lets_the_encrypted_flag_through)
{
    uint8_t buffer[FORMAT_HEADER_SIZE];

    /* the steg layer decides what to do with this, not the parser */
    make_header(buffer, 0);
    buffer[5] = FORMAT_FLAG_ENCRYPTED;

    cr_assert_eq(parse(buffer), STEG_OK);
}

Test(format, payload_type_has_to_be_known)
{
    uint8_t buffer[FORMAT_HEADER_SIZE];

    for (int type = 0; type <= 2; type++)
    {
        make_header(buffer, 0);
        buffer[6] = (uint8_t)type;

        cr_assert_eq(parse(buffer), STEG_OK, "type %d", type);
    }

    make_header(buffer, 0);
    buffer[6] = 3;
    cr_assert_eq(parse(buffer), STEG_ERR_FORMAT);

    make_header(buffer, 0);
    buffer[6] = 7;
    cr_assert_eq(parse(buffer), STEG_ERR_FORMAT);
}

Test(format, rejects_bad_fixed_fields)
{
    uint8_t buffer[FORMAT_HEADER_SIZE];
    FormatHeader parsed;

    make_header(buffer, 0);
    buffer[0] = 'X';
    cr_assert_eq(parse(buffer), STEG_ERR_FORMAT);

    make_header(buffer, 0);
    buffer[3] = 'X';
    cr_assert_eq(parse(buffer), STEG_ERR_FORMAT);

    make_header(buffer, 0);
    buffer[4] = 2;
    cr_assert_eq(parse(buffer), STEG_ERR_FORMAT);

    make_header(buffer, 0);
    buffer[7] = 1;
    cr_assert_eq(parse(buffer), STEG_ERR_FORMAT);

    make_header(buffer, 0);
    write_le16(&buffer[20], FORMAT_MAX_NAME + 1);
    cr_assert_eq(parse(buffer), STEG_ERR_FORMAT);

    make_header(buffer, 0);
    cr_assert_eq(format_parse_header(buffer, FORMAT_HEADER_SIZE - 1, 1000, &parsed), STEG_ERR_FORMAT);
}

Test(format, serialize_refuses_a_name_that_is_too_long)
{
    FormatHeader header;
    memset(&header, 0, sizeof(header));

    header.version = FORMAT_VERSION;
    header.name_length = FORMAT_MAX_NAME + 1;

    uint8_t *blob = NULL;
    size_t blob_size = 0;

    cr_assert_eq(format_serialize(&header, NULL, 0, &blob, &blob_size), STEG_ERR_USAGE);
    cr_assert_null(blob);
}
