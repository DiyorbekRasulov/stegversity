# Payload format, version 1

This is what `steg encode` hides in an image and what `steg decode` expects to find. The code that writes and reads it is `format_serialize` and `format_parse_header` in `src/format.c`.

## Where the bits go

The carrier is a 24 bit uncompressed BMP. The pixel bytes are taken in the order they sit in the file, starting at the pixel offset, and the padding at the end of each row is skipped (`image_byte_at` in `src/image.c`). For a normal BMP the first row in the file is the bottom row of the picture, so the data starts in the bottom left corner.

Each byte of the payload format takes the low bit of 8 pixel bytes, most significant bit first. So an image with `u` usable pixel bytes holds `u / 8` bytes of header plus filename plus payload, and `steg capacity` prints whatever is left once the header and filename are taken out.

Nothing else in the file is touched. The BMP header, row padding and any bytes after the pixel array (a V5 header can keep an ICC colour profile there) come out exactly as they went in.

## Layout

All multi byte fields are little endian and are written one byte at a time, never by writing a struct, so the layout does not depend on the compiler or the machine.

| offset | size | field |
|---|---|---|
| 0 | 4 | magic, the bytes `STEG` |
| 4 | 1 | version, always 1 |
| 5 | 1 | flags, bit 0 encrypted, bit 1 compressed, bits 2 to 7 reserved and must be 0 |
| 6 | 1 | payload type, 0 raw, 1 UTF 8 text, 2 file |
| 7 | 1 | reserved, must be 0 |
| 8 | 8 | payload length in bytes (uint64) |
| 16 | 4 | CRC32 (IEEE, the same one zlib uses) of the payload bytes only |
| 20 | 2 | filename length, 0 if there is none, at most 255 |
| 22 | n | filename bytes, no terminator |
| 22 + n | L | payload bytes |

The fixed part is 22 bytes. Text is stored as it was given, with no terminator. The format allows a filename on text too, but the CLI never sets one.

## Example

Hiding the text `meet at noon` (12 bytes) gives this fixed header, which I read back out of the low bits of an encoded image to check:

```
53 54 45 47   magic "STEG"
01            version 1
00            no flags
01            text
00            reserved
0c 00 00 00 00 00 00 00   length 12
d0 be f2 23   crc32 0x23f2bed0
00 00         no filename
```

The 12 bytes of text follow straight after, so the whole thing is 34 bytes, or 272 low bits.

## What the decoder checks

`steg_decode` in `src/steg.c` reads the 22 fixed bytes first and hands them to `format_parse_header`. It refuses the image, with exit code 3, if any of these hold:

- the image has fewer than 22 bytes of room, so no header could be in it
- the magic is not `STEG`
- the version is not 1 (once there is a version 2 the decoder should switch on this byte instead)
- a reserved flag bit is set, or the compressed flag is set, since nothing writes compressed data yet
- the payload type is above 2
- the reserved byte is not 0
- the filename length is over 255
- the header, filename and payload together would not fit in the image

That last check happens before anything is allocated, so a damaged length field cannot ask for gigabytes of memory.

After that the encrypted flag gives exit code 5, because this build has no decryption, and nothing is handed back unless the CRC of the payload matches, which otherwise gives exit code 7.

## What the CRC does not cover

The CRC covers the payload only, not the header. Flipping a header bit is almost always caught anyway, because the field it lands in fails one of the checks above or the length no longer matches the CRC. The one flip that gets through for a text payload is the low bit of the payload type, which turns text (1) into raw (0) and decodes the same bytes. `tests/test_steg.c` flips each of the 176 fixed header bits one at a time and checks exactly this.

A CRC is there to catch accidents, like an image that was edited or re-saved. It does nothing against someone who changes the payload on purpose and recomputes the CRC.

## Filenames

The stored filename came from whoever made the image, so `steg decode` never opens it as given. Without `--output` it refuses an empty name, `.`, `..`, or anything containing `/`, `\`, a byte below 0x20 or 0x7F (`steg_name_is_safe`), and then creates the file with `fopen(name, "wbx")`, which fails instead of overwriting a file that already exists.
