# stegversity

A steganography engine in C that hides a file or a message in the low bits of a 24 bit BMP image.

The core is written and tested: the BMP parser, the payload header, and the encoder and decoder that move payload bits in and out of the pixel bytes. The command line tool that ties them together is the part I am writing now, so `steg` does not do anything useful yet.

## Build and test

On Ubuntu or Debian:

```
sudo apt install build-essential pkg-config libcriterion-dev valgrind
make
make test
```

`make sanitize` runs the tests with AddressSanitizer and UndefinedBehaviorSanitizer, `make memcheck` runs them under Valgrind, and `make coverage` prints line coverage.

One test checks that reading past the end of an image aborts, so a line saying `Assertion ... failed` in the test output is expected.

## How it works

Every colour value in a 24 bit BMP is one byte. Replacing the lowest bit of a byte moves that colour by one step out of 256, which you cannot see.

```
original byte   10110100
hide a 1        10110101
```

A 22 byte header goes in front of the payload so the decoder can tell the image holds something, how long it is and whether it survived. The layout is described in `src/format.h`.

## License

MIT, see `LICENSE`.
