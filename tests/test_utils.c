#include <criterion/criterion.h>
#include <string.h>

#include "status.h"
#include "utils.h"

/*
 * test_utils.c
 *
 * the byte and bit helpers everything else is built on
 */

Test(utils, crc32_known_answer)
{
    /* the check value every crc32 ieee implementation has to give */
    const uint8_t input[] = "123456789";

    cr_assert_eq(crc32_compute(input, 9), 0xCBF43926u);
}

Test(utils, crc32_of_nothing_is_zero)
{
    cr_assert_eq(crc32_compute(NULL, 0), 0u);
}

Test(utils, little_endian_byte_order)
{
    uint8_t buffer[8];

    write_le16(buffer, 0x1122);
    cr_assert_eq(buffer[0], 0x22);
    cr_assert_eq(buffer[1], 0x11);
    cr_assert_eq(read_le16(buffer), 0x1122);

    write_le32(buffer, 0x11223344u);
    cr_assert_eq(buffer[0], 0x44);
    cr_assert_eq(buffer[3], 0x11);
    cr_assert_eq(read_le32(buffer), 0x11223344u);

    write_le64(buffer, 0x0102030405060708u);
    cr_assert_eq(buffer[0], 0x08);
    cr_assert_eq(buffer[7], 0x01);
    cr_assert_eq(read_le64(buffer), 0x0102030405060708u);
}

Test(utils, get_bit_counts_from_the_left)
{
    cr_assert_eq(get_bit(0x80, 0), 1);
    cr_assert_eq(get_bit(0x80, 7), 0);
    cr_assert_eq(get_bit(0x01, 7), 1);
    cr_assert_eq(get_bit(0x01, 0), 0);
}

Test(utils, set_lsb_only_touches_the_low_bit)
{
    cr_assert_eq(set_lsb(0xB4, 1), 0xB5);
    cr_assert_eq(set_lsb(0xB5, 0), 0xB4);
    cr_assert_eq(set_lsb(0xB5, 1), 0xB5);

    /* anything above bit zero in the new bit is ignored */
    cr_assert_eq(set_lsb(0x00, 0xFE), 0x00);
}

Test(status, every_code_has_its_own_message)
{
    const char *unknown = steg_status_string((StegStatus)99);

    for (int i = STEG_OK; i <= STEG_ERR_CORRUPT; i++)
    {
        const char *message = steg_status_string((StegStatus)i);

        cr_assert_str_neq(message, unknown, "code %d has no message", i);

        for (int j = STEG_OK; j < i; j++)
        {
            cr_assert_str_neq(message, steg_status_string((StegStatus)j),
                              "codes %d and %d share a message", i, j);
        }
    }
}
