# writes the three bmp fixtures with a writer other than this project
#
# the helper in tests/bmp_helper.c builds bmps the way this project
# thinks they should look, so testing the parser only against those
# would mean testing it against its own idea of the format, these
# come from a different writer
#
# normal.bmp     written by pillow itself, bottom up with a 40 byte header
# top_down.bmp   pillow pixels, header packed here with a negative height
# v5_icc.bmp     pillow pixels, 124 byte v5 header and a real srgb icc
#                profile stored after the pixel array, which is where the
#                v5 header says profiles may live
#
# pillow cannot write the last two on its own, so their headers are
# packed with struct following the microsoft bitmap documentation
#
# the icc profile pillow builds carries a creation date, so running
# this again gives a v5_icc.bmp with different profile bytes, the
# tests only check sizes and pixels so that does not matter
#
# run with: python3 tests/fixtures/make_fixtures.py

import os
import struct

from PIL import Image, ImageCms

HERE = os.path.dirname(os.path.abspath(__file__))


def picture(width, height):
    # a gradient with odd and even values so some low bits already match
    image = Image.new("RGB", (width, height))
    image.putdata([((x * 37) % 256, (y * 53) % 256, (x * y * 11) % 256)
                   for y in range(height) for x in range(width)])
    return image


def pixel_rows(image, top_down):
    # bmp rows are blue green red and padded to a multiple of four bytes
    width, height = image.size
    raw = image.tobytes("raw", "BGR")
    stride = (width * 3 + 3) & ~3
    rows = [raw[y * width * 3:(y + 1) * width * 3].ljust(stride, b"\0") for y in range(height)]
    if not top_down:
        rows.reverse()
    return b"".join(rows)


def write_top_down(path):
    image = picture(40, 30)
    pixels = pixel_rows(image, top_down=True)
    offset = 14 + 40
    info = struct.pack("<IiiHHIIiiII", 40, 40, -30, 1, 24, 0, len(pixels), 2835, 2835, 0, 0)
    header = struct.pack("<2sIHHI", b"BM", offset + len(pixels), 0, 0, offset)
    with open(path, "wb") as out:
        out.write(header + info + pixels)


def write_v5_icc(path):
    image = picture(33, 20)
    pixels = pixel_rows(image, top_down=False)
    profile = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
    offset = 14 + 124

    # the profile offset in a v5 header counts from the start of the
    # info header, not the start of the file
    profile_offset = 124 + len(pixels)

    info = struct.pack("<IiiHHIIiiII", 124, 33, 20, 1, 24, 0, len(pixels), 2835, 2835, 0, 0)

    # masks, then the colour space type, which is the four letters MBED
    # read as one big endian number and then stored little endian like
    # every other field, then endpoints and gamma left at zero
    info += struct.pack("<IIIII", 0, 0, 0, 0, 0x4D424544)
    info += bytes(36) + bytes(12)

    # intent, profile offset, profile size, reserved
    info += struct.pack("<IIII", 4, profile_offset, len(profile), 0)
    assert len(info) == 124

    total = offset + len(pixels) + len(profile)
    header = struct.pack("<2sIHHI", b"BM", total, 0, 0, offset)
    with open(path, "wb") as out:
        out.write(header + info + pixels + profile)


def main():
    picture(61, 40).save(os.path.join(HERE, "normal.bmp"), format="BMP")
    write_top_down(os.path.join(HERE, "top_down.bmp"))
    write_v5_icc(os.path.join(HERE, "v5_icc.bmp"))


if __name__ == "__main__":
    main()
