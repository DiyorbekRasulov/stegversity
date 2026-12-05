# Payload format, versions 1 and 2

This is what `steg encode` hides in an image and what `steg decode` expects to find. Version 1 is the plain layout, a readable header at the start of the low bits. Version 2, keyed mode, is what `--encrypt` writes: nothing readable at all without the password. Version 2 reuses the version 1 header inside its encrypted body, so the version 1 sections below apply to both.

The code that writes and reads the version 1 header is `format_serialize` and `format_parse_header` in `src/format.c`. Keyed mode is `src/keyed.c`.

## Where the bits go

The carrier is a 24 bit uncompressed BMP or an 8 bit PNG. For a BMP the pixel bytes are taken in the order they sit in the file, starting at the pixel offset, and the padding at the end of each row is skipped (`image_byte_at` in `src/image.c`). For a normal BMP the first row in the file is the bottom row of the picture, so the data starts in the bottom left corner.

Each byte of the payload format takes the low bit of 8 pixel bytes, most significant bit first. So an image with `u` usable pixel bytes holds `u / 8` bytes of header plus filename plus payload, and `steg capacity` prints whatever is left once the header and filename are taken out.

Nothing else in the file is touched. The BMP header, row padding and any bytes after the pixel array (a V5 header can keep an ICC colour profile there) come out exactly as they went in.

### PNG

A PNG carrier is decoded by libpng into rows of red, green and blue bytes, top row first, with no padding, so the samples run red, green, blue, pixel by pixel from the top left corner. Palette and grey images are expanded to RGB first, and 16 bit images are refused.

In an image with an alpha channel, a pixel whose alpha is 0 holds no samples at all. Its three bytes are skipped and the numbering carries on at the next visible pixel, so `u` counts only visible pixels times 3. Any other alpha, even 1, counts as visible. Alpha itself is never written to. Keyed mode numbers samples the same way, so the permutation only ever lands on visible pixels.

The PNG is then encoded again from scratch, as RGB or RGBA. Only the pixels survive: text, EXIF, colour profiles and every other ancillary chunk are dropped, and libpng adds an sRGB chunk. The compressed bytes depend on the zlib that wrote them, so two PNGs with the same pixels need not be byte identical.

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
- the version is not 1 (version 2 has no visible header at all, so it is never told apart by this byte, see keyed mode below)
- a reserved flag bit is set, or the compressed flag is set, since nothing writes compressed data yet
- the payload type is above 2
- the reserved byte is not 0
- the filename length is over 255
- the header, filename and payload together would not fit in the image

That last check happens before anything is allocated, so a damaged length field cannot ask for gigabytes of memory.

Nothing is handed back unless the CRC of the payload matches, which otherwise gives exit code 7. Encrypted payloads go a bit further, see below.

## What the CRC does not cover

The CRC covers the payload only, not the header. Flipping a header bit is almost always caught anyway, because the field it lands in fails one of the checks above or the length no longer matches the CRC. The one flip that gets through for a text payload is the low bit of the payload type, which turns text (1) into raw (0) and decodes the same bytes. `tests/test_steg.c` flips each of the 176 fixed header bits one at a time and checks exactly this.

A CRC is there to catch accidents, like an image that was edited or re-saved. It does nothing against someone who changes the payload on purpose and recomputes the CRC.

## Encrypted payloads, version 1

This is what `--encrypt` wrote before keyed mode existed. Nothing writes it any more (the tests still can, through `steg_encode_encrypted_v1`), but `steg decode` still reads it, and `tests/fixtures/v1_encrypted.bmp` was written by the old release to prove that.

When bit 0 of the flags is set, the payload bytes are not the data itself but

| size | field |
|---|---|
| 16 | salt for Argon2id |
| 24 | nonce for XChaCha20-Poly1305 |
| L | ciphertext, the same length as the original data |
| 16 | Poly1305 tag |

The payload length and the CRC cover all of these stored bytes, so an encrypted payload is always 56 bytes longer than the data inside it. The code is `crypto_seal` and `crypto_open` in `src/crypto.c`, which only call libsodium.

The key is `crypto_pwhash` (Argon2id, interactive limits) of the password and the salt. The associated data is the 22 byte fixed header with its 4 CRC bytes set to zero, followed by the filename. The CRC bytes are zeroed because the CRC is computed over the ciphertext, after encrypting, so the real value does not exist yet when the tag is made. Everything else in the header is covered, so changing the type, length or name makes decoding fail with exit code 5. The one exception is clearing the encrypted flag itself: decode then skips decryption and hands back the salt, nonce and ciphertext as if they were the data, which is useless without the password but is not reported as an error.

Decoding checks the CRC first, because it is cheap and Argon2id is slow on purpose. For an encrypted payload a CRC mismatch is reported the same way as a failed tag, exit code 5 and `wrong password, damaged data, or nothing hidden`, so the output never says whether the password or the data was the problem. A payload with the flag set and fewer than 56 stored bytes is refused the same way.

A build without libsodium refuses an encrypted payload with exit code 5 before reading it.

## Keyed mode, version 2

The weakness of version 1 encryption is that the header is still plaintext. `STEG`, the length and the filename sit in the first low bits of the image, so anyone can see the image holds data and how much, even though they cannot read it. `steg detect` finds every one of those images by signature alone.

Keyed mode leaves nothing readable. Everything except a random salt is ciphertext, and the ciphertext is scattered in an order that only the password reproduces.

### Where the bits go

The carrier samples are numbered the same way as in version 1 (pixel bytes in file order, row padding skipped). With `M` usable samples:

| samples | holds |
|---|---|
| 0 to 127 | the 16 byte salt, in plain order, most significant bit first, exactly as version 1 would write 16 bytes |
| 128 to M − 1 | the sealed data, bit `k` in sample `128 + P(k)` |

`P` is a keyed permutation of `0 .. M − 129`, described below. The sealed data is a stream of bytes, each written most significant bit first, so sealed bit `k` is bit `7 − (k mod 8)` of sealed byte `k / 8`. Samples that `P` does not reach for a given message are left alone.

### The sealed data

| sealed bytes | size | field |
|---|---|---|
| 0 | 24 | length block: 8 byte little endian length `n` of the body plaintext, sealed with nonce counter 0, then its 16 byte tag |
| 24 | n + 16 | body: the version 1 header, filename and payload (exactly the version 1 layout above, flags 0), sealed with nonce counter 1, then its tag |

So a keyed image costs `16 + 24 + 16 = 56` bytes over the body, and the body itself is the 22 byte header plus the filename. The capacity `steg capacity --encrypt` prints is

```
floor((M − 128) / 8) − 24 − 16 − 22 − filename length
```

which for every image works out to the same number as version 1 encryption, `floor(M / 8) − 22 − 56 − filename length`, because 128 samples is exactly 16 bytes. The tests check both at exactly that size and at one byte over, which is refused with exit code 4 before anything is written.

Hiding `meet at noon` with no filename takes 128 salt bits plus `(24 + 34 + 16) × 8 = 592` sealed bits, 720 low bits in all, against 272 for the plain version 1 encode.

### Keys

```
master     = Argon2id(password, salt)                  crypto_pwhash, interactive limits, 32 bytes
encryption = KDF(master, id 1, context "stegkey2")     crypto_kdf_derive_from_key, 32 bytes
position   = KDF(master, id 2, context "stegkey2")     crypto_kdf_derive_from_key, 16 bytes
matching   = KDF(master, id 3, context "stegkey2")     crypto_kdf_derive_from_key, 16 bytes
```

The master key is never used directly. The encryption key only seals, the position key only orders, and the matching key only picks the ±1 steps of `--method match` (below), so learning one says nothing about the others. The code is `crypto_derive_keys` in `src/crypto.c`.

Both blocks use XChaCha20-Poly1305 (`crypto_aead_xchacha20poly1305_ietf`) with the encryption key. The 24 byte nonce is the block's counter as 8 little endian bytes followed by 16 zero bytes. The associated data is the ASCII string `steg v2 len` for the length block and `steg v2 body` for the body.

### Why fixed nonces are safe here

XChaCha20-Poly1305 needs every (key, nonce) pair to be used for at most one message. Reusing one leaks the XOR of two plaintexts and lets an attacker forge tags.

- The key changes on every encode. Each encode draws a fresh 16 byte salt from `randombytes_buf`, and the key is derived from that salt. Two encodes only share a key if they share both the password and a 128 bit random salt. By the birthday bound that is about 1 in 2^64 even after 2^32 encodes with the same password.
- Under one key, exactly two messages are sealed, with nonces 0 and 1, which differ. Nothing ever seals a third message under the same key, because re-encoding the same image draws a new salt and therefore a new key.
- The two blocks cannot be swapped. They have different nonces and different associated data, so a length block presented as a body (or the other way round) fails its tag.

The one way this breaks is a random number generator that repeats a salt. A random nonce would not help then, because it comes from the same generator and would repeat too. So storing a random 24 byte nonce per block would cost 48 bytes of capacity and buy nothing.

### The permutation

Shuffling an array of every sample index would cost 8 bytes per sample, 288 MB for a 12 megapixel photo. Instead `P` is computed one index at a time with no memory (`keyed_permutation_apply` in `src/keyed.c`):

- Let `N = M − 128`, and let `h` be the smallest whole number, at least 1, with `2^(2h) ≥ N`.
- Split an index into a high half `L` and a low half `R` of `h` bits each. Run 8 Feistel rounds. Round `r` sets `(L, R) = (R, L xor F(r, R))`, where `F` is SipHash-2-4 keyed with the position key, applied to the byte `r` followed by `R` as 8 little endian bytes, and the result is truncated to the low `h` bits. Output `L · 2^h + R`.
- That is a bijection on `0 .. 2^(2h) − 1`. If the output is `N` or more, run it again on the output until it lands below `N` (cycle walking). Because `2^(2h) < 4N`, this takes under 4 passes on average.

The plan suggested keyed BLAKE2b for `F`. SipHash is a pseudorandom function designed for exactly this kind of short input, and it is several times faster per call. A full capacity encode of a 12 megapixel photo makes hundreds of millions of round function calls, so the speed matters.

The permutation is not what keeps the data secret, the AEAD is. Someone who could invert `P` would know which samples hold ciphertext and still could not read it or change it undetected. `P` only has to spread the bits in an order that cannot be reproduced without the key. The tests check that it is a bijection for every `N` from 1 to 3000, that the same key gives the same order, that changing one key bit changes it, and that 100000 positions over `N ≈ 10^6` pass a chi-square uniformity check.

### Decoding

`steg decode` has to be given a password (`--encrypt` or `--password-stdin`), because a keyed image has nothing that says it needs one. With a password:

1. If the first 22 low bytes parse as a version 1 header, the version 1 path is used, encrypted or not.
2. Otherwise read the salt, derive the keys, read the 24 sealed length bytes from their permuted positions and open them.
3. Check `22 ≤ n ≤ floor(N / 8) − 24 − 16`, the room actually left in the image, before allocating anything.
4. Read and open the body, then parse the version 1 header inside it, and check the header, filename and payload use exactly `n` bytes, the flags are 0 and the CRC matches.

Every failure from step 2 on, other than running out of memory, is exit code 5 with the message `wrong password, damaged data, or nothing hidden`. That includes an image too small for the salt or the length block, and a carrier with nothing hidden in it at all. A wrong password and an empty image cannot be told apart, which is the point: without the password, the decoder gives away nothing an attacker could not see anyway. `tests/cli_test.sh` checks that the two messages are byte for byte the same, and `tests/test_keyed.c` checks the status and the returned struct.

Without a password a keyed image reads exactly like an image with nothing in it, exit code 3.

A keyed image starts with 16 random bytes, so with odds of 1 in 2^32 those happen to spell `STEG`, and then the rest of the version 1 checks would also have to pass before step 1 takes the wrong path. That is not handled, the odds are too small to matter.

A build without libsodium cannot derive keys, so it refuses `decode --encrypt` with exit code 5 and never tries keyed mode.

## Filenames

The stored filename came from whoever made the image, so `steg decode` never opens it as given. Without `--output` it refuses an empty name, `.`, `..`, or anything containing `/`, `\`, a byte below 0x20 or 0x7F (`steg_name_is_safe`), and then creates the file with `fopen(name, "wbx")`, which fails instead of overwriting a file that already exists.

## LSB matching

`--method match` changes how a bit is written, not where or in what format, so nothing in this file changes for it and the decoder does not know which method was used. A byte whose low bit already holds the bit is left alone, as with replacement. Otherwise it becomes `byte + 1` or `byte - 1`: always `+1` at 0 and always `-1` at 255, and in between the low bit of SipHash-2-4 of the sample index (8 bytes, little endian) picks, keyed with a fresh random 16 byte key for a plain encode or with the matching key in keyed mode. The code is `embed_bit` in `src/encode.c`. In keyed mode the salt is written the same way, since the keys exist before anything is written.
