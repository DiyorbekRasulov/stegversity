# Benchmarks

`make bench` builds `bench/bench.c` with the release flags and prints the table below. It times the engine on images held in memory, so disk speed is not part of it. Each image is filled with pseudo random pixels and given a payload of half its plain capacity. Every number is the median of 20 calls.

Measured on:

- an Intel Xeon at 2.30 GHz, in a 4 vCPU Linux container (kernel 6.18), one thread
- gcc 13.3.0, `-O2`, with the project's usual warning flags
- libsodium and libpng from Ubuntu 24.04
- Node 22.23.5 and emsdk 7.0.2 for the WebAssembly row

Times on another machine will differ. The ratios between rows are the useful part.

## Encode, decode and detect

| image | payload | embed loop | encode | decode | detect |
|---|---|---|---|---|---|
| 1 MP (1000x1000) | 0.2 MB | 2.2 ms | 4.3 ms | 2.5 ms | 27.5 ms |
| 12 MP (4000x3000) | 2.2 MB | 26.5 ms | 62.5 ms | 44.6 ms | 343.2 ms |
| 48 MP (8000x6000) | 9.0 MB | 108.6 ms | 255.0 ms | 185.4 ms | 1395.5 ms |

- **embed loop** is `encode_data` alone, writing the bits into an image that is already parsed.
- **encode** is `steg_encode`, the whole call the CLI makes: it parses the BMP, writes the header and the payload, and writes the BMP back out.
- **decode** is `steg_decode`, checked against the payload every run.
- **detect** parses the image and runs all four tests from `steg detect`.

The 48 MP image is 144 MB as a BMP. That is over the 64 MB the CLI will read from disk, so only the library can handle an image that size.

Detect takes about five times as long as encode. Most of that is RS analysis, which classifies groups of pixels in every channel several times over (`classify` and `tally_channel` in the profile below).

## One password guess

Keyed mode runs Argon2id with libsodium's interactive limits, 2 passes over 64 MiB. One derivation, which is what each password guess costs an attacker, took **35.0 ms** here (median of 5). A second run on a fresh checkout gave 42.0 ms, since this is a shared virtual machine. That works out to roughly 24 to 28 guesses a second per core of this kind. A GPU or a dedicated cracking rig does better, but the 64 MiB per guess is what limits how many it can run in parallel. The cost slows down guessing a good password. It does not save a short one: see [THREAT_MODEL.md](THREAT_MODEL.md).

## Native and WebAssembly

`node bench/wasm_bench.mjs web/public/engine/steg.js` runs the same encode on a 12 MP image in the WebAssembly build.

| build | 12 MP encode |
|---|---|
| native, default malloc | 62.5 ms |
| native, malloc keeping freed memory | 41.9 ms |
| WebAssembly in Node | 51.9 ms |

The native default looks slower than the WebAssembly build because glibc hands each 36 MB buffer back to the kernel when it is freed, so every call page-faults fresh memory in. WebAssembly memory only grows and is reused. Running native with `GLIBC_TUNABLES=glibc.malloc.mmap_threshold=4294967295:glibc.malloc.trim_threshold=4294967295`, so freed memory is kept, gives 41.9 ms. Compared that way, WebAssembly is about 1.24 times slower than native.

## The optimisation: walking rows instead of dividing

The profile was taken with Callgrind (`valgrind --tool=callgrind build/release/bench 1`), because `perf` has no build for this container's kernel. On the whole benchmark the RS functions were hottest (`classify` 23%, `tally_channel` 17%), since detect is the slowest column. On encode and decode, the path every user runs, the cost was in `image_byte_at` (14% of everything) and `embed_bit` (11%).

`image_byte_at` turns a sample number into an address with a division and a modulo, and runs an `assert` that recomputes the image size, once for every bit. Two changes fixed that:

1. **An `ImageCursor`** in `src/image.h`. The plain encoder and decoder now start a cursor once and step it along the rows, wrapping and skipping the padding at the end of each row. A PNG with transparent pixels still goes through `image_byte_at`, because its samples follow a list rather than rows.
2. **A loop for plain replace mode** in `encode_data`. It writes each bit in place, instead of calling `get_bit` and `embed_bit` for it. LSB matching keeps the old loop, because it needs the sample number for its coin.

Before and after, median of 20 runs, same machine:

| image | embed loop | encode | decode |
|---|---|---|---|
| 1 MP | 6.5 → 2.2 ms | 9.0 → 4.3 ms | 4.4 → 2.5 ms |
| 12 MP | 76.7 → 26.5 ms | 113.5 → 62.5 ms | 65.5 → 44.6 ms |
| 48 MP | 306.0 → 108.6 ms | 453.1 → 255.0 ms | 262.3 → 185.4 ms |

That is 2.8 times faster in the embed loop and 1.8 times faster end to end for encode. Detect did not change, and was not meant to.

The output is byte identical:

- **Tests.** All the unit and CLI tests pass, and a new one checks that the cursor lands on the same byte as `image_byte_at` from every starting point, at widths with 0, 1 and 3 bytes of row padding.
- **The eval photos.** Each of the 300 photos in the detection set was encoded with the same 20,000 byte file by the binary from before the change and by the one after. All 300 outputs had the same SHA-256 (the list of hashes itself hashes to `16dcf2b3…`), and every one decoded back to the payload.
