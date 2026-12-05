# stegversity

[![ci](https://github.com/DiyorbekRasulov/stegversity/actions/workflows/ci.yml/badge.svg)](https://github.com/DiyorbekRasulov/stegversity/actions/workflows/ci.yml)

A command line tool, written in C, that hides a file or a message in the low bits of a 24 bit BMP image and gets it back out.

<p>
<img src="docs/carrier.png" width="300" alt="the carrier picture">
<img src="docs/change.png" width="300" alt="change map, black except a band of coloured noise along the bottom">
</p>

On the left is a 300 by 200 picture. On the right is what changed when I hid 6000 random bytes in it, made with `steg diff`: black means the byte is untouched, colour means its lowest bit flipped. You cannot see any difference between the picture before and after.

```
git clone https://github.com/DiyorbekRasulov/stegversity.git && cd stegversity
make
build/release/steg encode --carrier carrier.bmp --file notes.pdf --output secret.bmp
```

These need a `carrier.bmp` and a file to hide first. `carrier.bmp` can be any 24 bit BMP (the next section shows how to make one) and `notes.pdf` any file that fits. To get it back, run `build/release/steg decode --carrier secret.bmp`. There is also a [version that runs in the browser](https://diyorbekrasulov.github.io/stegversity/), built from the same C code.

## Using it

It only takes 24 bit uncompressed BMP files. ImageMagick (`sudo apt install imagemagick`) turns any picture into one:

```
convert photo.jpg -alpha off -type TrueColor BMP3:carrier.bmp
```

```
build/release/steg capacity --carrier carrier.bmp --file notes.pdf
build/release/steg encode --carrier carrier.bmp --text "meet at noon" --output note.bmp
build/release/steg decode --carrier note.bmp
```

`capacity` prints how many bytes fit once the header and that file's name are in. For the 300 by 200 picture above (`docs/carrier.png`, converted with the line above) that is 22478 bytes of text, or 22469 for a file called `notes.pdf`, since the name is stored too. Only the name's length matters, so the file does not have to exist yet.

`decode` prints a message to stdout exactly as it was hidden. A hidden file is written under its stored name in the current folder, unless you pass `--output path`.

The exit code says what went wrong: 1 bad arguments, 2 file error, 3 not a format this tool understands, 4 carrier too small, 5 wrong password, damaged encrypted data or no encryption in this build, 6 out of memory, 7 the hidden data is damaged.

## Encryption

```
build/release/steg encode --carrier carrier.bmp --file notes.pdf --output secret.bmp --encrypt
build/release/steg decode --carrier secret.bmp
```

`--encrypt` asks for a password twice with echo turned off, and `decode` asks once when it finds an encrypted payload. For scripts, `--password-stdin` reads the password from the first line of stdin instead. It never comes from a command line argument, because anything in argv shows up in `ps` for every user on the machine and ends up in shell history.

I did not write any of the cryptography. It all comes from libsodium (`src/crypto.c`). The password goes through Argon2id with libsodium's interactive limits and a random 16 byte salt to make a key, and the payload is encrypted with XChaCha20-Poly1305 under a random 24 byte nonce. The 22 byte header and the filename are authenticated too, so changing the payload type or the name breaks decryption just like changing the ciphertext does. A wrong password and damaged data both give exit code 5 with `incorrect password or corrupted data`, since from the inside they look the same.

Encryption costs 56 bytes of room (salt, nonce and tag), which `capacity --encrypt` takes off. It is only built in when `pkg-config` finds libsodium (`sudo apt install libsodium-dev`). Without it `--help` says so on its last line, `encode --encrypt` is refused rather than quietly storing plaintext, and an encrypted image exits with 5. The browser version is built without it.

## How it works

Every colour value in a 24 bit BMP is one byte. I replace the lowest bit of each byte with one bit of the data, which moves that colour by one step out of 256. This is the diagram from `src/encode.h`:

```
original byte
10110100

hide a 1 in it
10110101

only the last bit moved so the picture looks identical
```

The bytes are used in the order they sit in the file, skipping the padding at the end of each row, so one byte of data takes 8 pixel bytes.

You can watch it happen:

```
build/release/steg diff --original carrier.bmp --encoded secret.bmp --map change.bmp
```

For the picture at the top, with the 6000 bytes in a file called `s.bin`, this printed 48216 bits written, which is (22 + 5 + 6000) times 8 for the header, the name and the data. It also printed 24076 of the 180000 pixel bytes changed (13.37%), with a max delta of 1 and no padding touched. That count changes from run to run because the data is random. About half the written bits change nothing, because the low bit of that byte already matched the bit being hidden.

The map also shows why this simple version is easy to catch. The data fills rows in order from the start of the pixel array, which in a normal BMP is the bottom row of the picture, and stops dead where the payload ends. Noise in the low bits that is random up to one row and perfectly smooth after it is exactly what statistical tests look for.

## Payload format

A 22 byte header goes in front of the data so the decoder can tell there is something there, how long it is and whether it came out intact. Multi byte fields are little endian.

| offset | size | field |
|---|---|---|
| 0 | 4 | magic, `STEG` |
| 4 | 1 | version, 1 |
| 5 | 1 | flags, bit 0 encrypted, bit 1 compressed, the rest must be 0 |
| 6 | 1 | payload type, 0 raw, 1 text, 2 file |
| 7 | 1 | reserved, 0 |
| 8 | 8 | payload length |
| 16 | 4 | CRC32 of the payload only |
| 20 | 2 | filename length, up to 255 |
| 22 | n | filename |
| 22 + n | L | payload |

[`docs/FORMAT.md`](docs/FORMAT.md) has the full spec, a worked example and every check the decoder makes.

## Bugs I found

The BMP parser is where nearly all of these were, which makes sense, since it is the part that reads bytes from a file someone else wrote.

**Row padding was ignored.** Every row of a BMP is padded to a multiple of 4 bytes, but I computed the pixel data size as width times height times 3. That is only right when the width is a multiple of 4, so for most images the read asked for fewer bytes than the pixel array holds: padding was taken as pixels, the end of the pixel array was never read, and the saved file lost up to 3 bytes per row. The size now comes from a row stride rounded up with `(raw + 3) & ~3`, and the encoder skips the padding bytes.

**A negative height was used directly.** A negative height means the rows are stored top to bottom, but I multiplied it straight into the size, got a negative number and passed that to `malloc`, so every top down BMP failed to load. Now the sign sets a `top_down` flag and the absolute value is the height. `INT32_MIN` is rejected, because negating it overflows.

**I assumed the header was always 54 bytes.** Newer BMP headers are longer, so the pixels can start at offset 138 or later. Reading seeked to the pixel offset and worked, but saving wrote only the 54 bytes I had, then seeked and wrote the pixels, so everything between byte 54 and the offset came out as zeros. On the Pillow V5 test fixture that wiped 84 bytes of colour masks, colour space and profile fields, while the header still said it was 124 bytes long. The parser now keeps every byte before the pixel offset and writes it all back.

**Header fields were read with type punned pointers.** Code like `*(int *)&header[18]` reads a 4 byte int from an address that is not 4 byte aligned, which is undefined behavior, and it only gives the right number on a little endian machine. It worked on my laptop because x86 forgives unaligned loads, and UBSan reports it as `load of misaligned address`. Fields are now built from single bytes with shifts in `read_le32` and friends.

**Compression was never checked.** The compression field at offset 30 was not read, so a 24 bit BMP with compression set was accepted and its compressed bytes were treated as raw pixels, and the encoder would happily write into them. Anything other than 0 (uncompressed) is now rejected, along with a planes field that is not 1.

**The DIB header size was never checked.** An old OS/2 BMP has a 12 byte header with 16 bit width and height, and it was only rejected by luck, because its fields misread as a width over 65535. The parser now reads the header size at offset 14 and requires at least 40 bytes that fit before the pixel offset.

**Bytes after the pixels were dropped.** A BMP can store data after the pixel array, and a V5 header can keep an ICC colour profile there. My save threw it away. Run through the old code, the Pillow V5 test fixture shrank from 2726 to 2118 bytes, losing its 588 byte profile and 20 bytes of row padding, and its size field no longer matched. Those bytes are now kept and written back.

**Unknown flags were let through.** The payload header did not check the reserved flag bits or the payload type, so a file with the encrypted flag set would have been decoded as if it were plain bytes. Reserved bits, the compressed flag and types above 2 are now format errors, and the encrypted flag gives its own exit code.

The fuzzer has not found anything yet. The longest run I did, `make fuzz FUZZ_SECONDS=600`, did 31343603 runs in 601 seconds with no crash, starting from the three fixtures and one encoded image. I take that as a sign the checks above hold, not as proof.

## Build and test

On Ubuntu or Debian:

```
sudo apt install build-essential pkg-config libcriterion-dev libsodium-dev valgrind
make
make test
make sanitize
```

`make test` runs 80 Criterion unit tests (69 in a build without libsodium) and then `tests/cli_test.sh`, which drives the real binary through encode, decode, capacity, diff and encryption and checks every exit code. One unit test checks that reading past the end of an image aborts, so a line saying `Assertion ... failed` in the output is expected.

`make sanitize` runs all of that under AddressSanitizer and UndefinedBehaviorSanitizer, and `make memcheck` runs it under Valgrind. `make coverage` prints line coverage, which is 84.08% of the 1011 lines in `src/`. Most of what is missing is error handling for things that are hard to cause in a test, like a failed write or the terminal prompt.

```
sudo apt install clang libclang-rt-18-dev
make fuzz
```

`make fuzz` runs a libFuzzer harness (`tests/fuzz_decode.c`) that feeds random bytes to the parser and the whole decode path, for 60 seconds or as long as `FUZZ_SECONDS` says.

GitHub Actions runs every one of these on each push and pull request, and builds and tests once more without libsodium, see `.github/workflows/ci.yml`.

The browser version needs [emsdk](https://emscripten.org/docs/getting_started/downloads.html). With it set up, `make wasm` builds the page into `build/web`, and `make wasm-check` checks that the WebAssembly build and the native binary produce byte identical images from the same input, and that the native decoder reads what the browser wrote. CI builds the page with emsdk 7.0.2 and publishes it to GitHub Pages from `main`.

## Security and limits

- Every header field, in the BMP and in the payload header, is checked before it is used to size an allocation or index into a buffer. The payload length is checked against what the image can hold before anything is allocated.
- The stored filename is never trusted. Without `--output`, decode refuses names like `../evil`, `.` or anything with a slash or a control character, and will not overwrite a file that already exists.
- LSB embedding is detectable. Plain sequential LSB like this does not hide that a message exists, it only hides it from someone who is not looking. Statistical tests such as chi square can spot it.
- Without `--encrypt`, anyone who runs this tool on the image gets the data.
- Encryption hides what the message says, not that there is one. The changed low bits are still there for a statistical test to find, and the stored length shows roughly how big the message is. The stored filename and the payload type are authenticated but not encrypted, so anyone who reads the header sees the original name, for example `notes.pdf`.
- A weak password can still be guessed. Argon2id makes each guess slow and memory hungry, it does not make a short password safe.
- Only 24 bit uncompressed BMP is supported.
- Anything that re-saves the image with compression or edits the pixels destroys the hidden data. Converting to JPEG and back will, cropping will, and so will most image editors.
- The CRC catches accidental damage, not someone deliberately changing the data.

## Layout

```
src/main.c      the command line interface, the only file that knows about paths
src/steg.c      encode, decode and capacity, ties the other pieces together
src/image.c     BMP parsing and writing, every header check lives here
src/format.c    writes and validates the 22 byte payload header
src/crypto.c    the libsodium calls, key derivation, encryption and wiping keys
src/encode.c    writes bits into the low bit of each pixel byte
src/decode.c    reads them back
src/diff.c      compares an original and an encoded image, makes the change map
src/fileio.c    reading and writing whole files
src/utils.c     little endian helpers, CRC32, bit helpers
src/status.c    the status codes and their messages
web/            wasm_api.c, the page and its script
tests/          unit tests, the cli test script, fixtures and the fuzz harness
docs/           FORMAT.md and the pictures above
```

## License

MIT, see `LICENSE`.
