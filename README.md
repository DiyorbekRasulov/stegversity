# stegversity

[![ci](https://github.com/DiyorbekRasulov/stegversity/actions/workflows/ci.yml/badge.svg)](https://github.com/DiyorbekRasulov/stegversity/actions/workflows/ci.yml)

A steganography tool in C that hides a file or a message in the low bits of a 24 bit BMP image.

## Build and test

On Ubuntu or Debian:

```
sudo apt install build-essential pkg-config libcriterion-dev valgrind
make
make test
```

`make test` runs the unit tests and then `tests/cli_test.sh`, which drives the real binary. GitHub Actions runs the build, `make test`, `make sanitize`, `make memcheck` and a 60 second `make fuzz` on every push and pull request, see `.github/workflows/ci.yml`. `make sanitize` runs everything with AddressSanitizer and UndefinedBehaviorSanitizer, `make memcheck` runs it under Valgrind, and `make coverage` prints line coverage. `make fuzz` runs a libFuzzer harness against the parser and decoder for 60 seconds, or as long as `FUZZ_SECONDS` says. It needs clang (`sudo apt install clang libclang-rt-18-dev`).

One unit test checks that reading past the end of an image aborts, so a line saying `Assertion ... failed` in the test output is expected.

## Using it

The binary ends up in `build/release/steg`. It only takes 24 bit uncompressed BMP files. ImageMagick (`sudo apt install imagemagick`) turns any picture into one:

```
convert photo.jpg -alpha off -type TrueColor BMP3:carrier.bmp
```

To hide a file and get it back:

```
build/release/steg capacity --carrier carrier.bmp --file notes.pdf
build/release/steg encode --carrier carrier.bmp --file notes.pdf --output secret.bmp
build/release/steg decode --carrier secret.bmp
```

`capacity` prints how many bytes fit once the header and that file's name are in. Only the name's length matters, so the file does not have to exist yet, and leaving out `--file` gives the room for a text message. `decode` writes the hidden file under its stored name in the current folder. When it uses the stored name it will not overwrite a file that already exists, and it refuses a name like `../evil` that could point outside the folder, exiting with 1. Passing `--output path` writes to that path instead, replacing whatever is there, since you picked it.

To hide a short message instead:

```
build/release/steg encode --carrier carrier.bmp --text "meet at noon" --output note.bmp
build/release/steg decode --carrier note.bmp
```

The message goes to stdout exactly as it was hidden, so it can be piped or redirected.

There is no encryption yet. `capacity --encrypt` only shows how much room an encrypted payload would have, and `encode --encrypt` is refused rather than quietly storing plaintext.

The exit code says what went wrong: 1 bad arguments, 2 file error, 3 not a format this tool understands, 4 carrier too small, 5 encrypted, 6 out of memory, 7 the hidden data is damaged.

## Seeing what changed

```
build/release/steg diff --original carrier.bmp --encoded secret.bmp --map change.bmp
```

This compares the two images byte by byte and prints how many bits were written, how many pixel bytes actually changed, the biggest change to any byte, and whether any row padding or bytes after the pixels were touched. `change.bmp` is black wherever nothing changed, and a changed byte is 255 in its own channel. A pixel where only the blue byte changed shows pure blue, and pixels with more than one changed byte show the mixed colour.

When I hid 6000 random bytes in a 300 by 200 picture, 48216 bits were written but only 24023 of the 180000 pixel bytes changed (13.34%). About half the written bits change nothing, because the low bit of that byte already matched the bit being hidden.

The map also shows the payload filling rows in order from the start of the pixel data, which for a normal BMP is the bottom row of the picture. Every byte after the payload ends is untouched. That pattern is a big part of why plain sequential LSB is easy to detect.

## How it works

Every colour value in a 24 bit BMP is one byte. Replacing the lowest bit of a byte moves that colour by one step out of 256, which you cannot see.

```
original byte   10110100
hide a 1        10110101
```

A 22 byte header goes in front of the payload so the decoder can tell the image holds something, how long it is and whether it survived. The layout is described in `src/format.h`.

## License

MIT, see `LICENSE`.
