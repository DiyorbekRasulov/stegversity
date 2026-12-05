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
# photo.bmp      a 256 x 256 crop of the astronaut picture that ships
#                with scikit-image (a nasa photo, public domain), the
#                detect tests need real photo noise, which a gradient
#                does not have, written by pillow like normal.bmp
#
# the png fixtures are all written by pillow
#
# rgb.png        8 bit rgb
# rgba.png       8 bit rgba, the left 8 columns fully transparent with
#                colours that are not black, the next 8 half transparent,
#                and a text chunk the encoder is expected to drop
# palette.png    a 64 colour palette image, which libpng hands over as rgb
# gray16.png     16 bit grey, which the parser has to refuse
#
# pillow cannot write the last two bmps on its own, so their headers are
# packed with struct following the microsoft bitmap documentation
#
# the icc profile pillow builds carries a creation date, so running
# this again gives a v5_icc.bmp with different profile bytes, the
# tests only check sizes and pixels so that does not matter
#
# v1_encrypted.bmp is not made here, it is normal.bmp encoded with
# --encrypt by the release before keyed mode (commit f4a4071), password
# hunter2, text "written by version 1", so the decoder is tested against
# a file the old code really wrote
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


def write_photo(path):
    # only needed for photo.bmp, so the other three still build without it
    from skimage import data

    crop = Image.fromarray(data.astronaut()).convert("RGB").crop((0, 256, 256, 512))
    crop.save(path, format="BMP")


def write_pngs():
    from PIL import PngImagePlugin

    picture(61, 40).save(os.path.join(HERE, "rgb.png"))

    rgba = picture(48, 32).convert("RGBA")
    rgba.putdata([(r, g, b, 0 if i % 48 < 8 else 128 if i % 48 < 16 else 255)
                  for i, (r, g, b, _) in enumerate(rgba.getdata())])
    info = PngImagePlugin.PngInfo()
    info.add_text("Comment", "written by make_fixtures.py")
    rgba.save(os.path.join(HERE, "rgba.png"), pnginfo=info)

    picture(40, 30).convert("P", palette=Image.ADAPTIVE, colors=64).save(os.path.join(HERE, "palette.png"))

    gray = Image.new("I;16", (16, 16))
    gray.putdata([(x * 16 + y) * 257 for y in range(16) for x in range(16)])
    gray.save(os.path.join(HERE, "gray16.png"))


def main():
    picture(61, 40).save(os.path.join(HERE, "normal.bmp"), format="BMP")
    write_photo(os.path.join(HERE, "photo.bmp"))
    write_top_down(os.path.join(HERE, "top_down.bmp"))
    write_v5_icc(os.path.join(HERE, "v5_icc.bmp"))
    write_pngs()


if __name__ == "__main__":
    main()
