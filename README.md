# stegversity

[![ci](https://github.com/DiyorbekRasulov/stegversity/actions/workflows/ci.yml/badge.svg)](https://github.com/DiyorbekRasulov/stegversity/actions/workflows/ci.yml)

A steganography engine in C that hides a file or a message in the low bits of a BMP or PNG, and a steganalysis tool that tries to catch it. **[Try it in the browser](https://diyorbekrasulov.github.io/stegversity/)**: it runs the same C, compiled to WebAssembly.

<img src="docs/demo.gif" width="800" alt="The web page: a sample photo gets a message hidden in it, the change map is zoomed to show the flipped bits along the bottom row, then the detector catches the encrypted example and misses the encrypted one with LSB matching">

- **141 unit tests**, 87.41% line coverage, clean under ASan, UBSan and Valgrind on every push
- **83 million fuzzed inputs** in two 10 minute runs, plus four harnesses for 60 seconds each on every push
- **9 parser and format bugs** found and fixed, one of them by the fuzzer
- **RS steganalysis AUC from 0.988 to 0.500** on 300 photos, by adding LSB matching to keyed mode

## Breaking my own steganography

I wrote the encoder first, then `steg detect` to attack it, then changed the encoder until the attack stopped working, measuring each step on 300 photos ([docs/DETECTION.md](docs/DETECTION.md)). The plain version stores a plaintext header, so the signature check catches every image, and even without that a prefix scan with chi-square finds 99.3% of images at half capacity. Keyed mode (`--encrypt`) removes the header and scatters the bits with a password-derived Feistel permutation, which drops the signature to 0% and the scan to 32.0%. RS analysis still caught 100% of them, because replacing low bits leaves the same trace wherever the bits go. LSB matching steps each changed byte up or down by one instead, and that took RS to an AUC of 0.500, no better than a coin flip. It means these four detectors are blind to it, not that it is undetectable: detectors built for LSB matching exist, and I have not written one.

ROC AUC at 10% and 50% of capacity, on the half of the photos the thresholds were not picked on. 0.5 is chance:

| method | signature | chi-square p | prefix scan | RS |
|---|---|---|---|---|
| plain encode | 1.000 / 1.000 | 0.514 / 0.622 | 0.877 / 0.987 | 0.802 / 0.978 |
| `--encrypt` | 0.500 / 0.500 | 0.511 / 0.618 | 0.534 / 0.734 | 0.827 / 0.988 |
| `--encrypt --method match` | 0.500 / 0.500 | 0.500 / 0.518 | 0.507 / 0.563 | 0.500 / 0.500 |

## Bugs I found

The parsers are where nearly all of these were, which makes sense, since they are the part that reads bytes from a file someone else wrote.

**Row padding was ignored.** Every row of a BMP is padded to a multiple of 4 bytes, but I computed the pixel data size as width times height times 3. That is only right when the width is a multiple of 4, so for most images the read asked for fewer bytes than the pixel array holds: padding was taken as pixels, the end of the pixel array was never read, and the saved file lost up to 3 bytes per row. The size now comes from a row stride rounded up with `(raw + 3) & ~3`, and the encoder skips the padding bytes.

**A negative height was used directly.** A negative height means the rows are stored top to bottom, but I multiplied it straight into the size, got a negative number and passed that to `malloc`, so every top down BMP failed to load. Now the sign sets a `top_down` flag and the absolute value is the height. `INT32_MIN` is rejected, because negating it overflows.

**I assumed the header was always 54 bytes.** Newer BMP headers are longer, so the pixels can start at offset 138 or later. Reading seeked to the pixel offset and worked, but saving wrote only the 54 bytes I had, then seeked and wrote the pixels, so everything between byte 54 and the offset came out as zeros. On the Pillow V5 test fixture that wiped 84 bytes of colour masks, colour space and profile fields, while the header still said it was 124 bytes long. The parser now keeps every byte before the pixel offset and writes it all back.

**Header fields were read with type punned pointers.** Code like `*(int *)&header[18]` reads a 4 byte int from an address that is not 4 byte aligned, which is undefined behavior, and it only gives the right number on a little endian machine. It worked on my laptop because x86 forgives unaligned loads, and UBSan reports it as `load of misaligned address`. Fields are now built from single bytes with shifts in `read_le32` and friends.

**Compression was never checked.** The compression field at offset 30 was not read, so a 24 bit BMP with compression set was accepted and its compressed bytes were treated as raw pixels, and the encoder would happily write into them. Anything other than 0 (uncompressed) is now rejected, along with a planes field that is not 1.

**The DIB header size was never checked.** An old OS/2 BMP has a 12 byte header with 16 bit width and height, and it was only rejected by luck, because its fields misread as a width over 65535. The parser now reads the header size at offset 14 and requires at least 40 bytes that fit before the pixel offset.

**Bytes after the pixels were dropped.** A BMP can store data after the pixel array, and a V5 header can keep an ICC colour profile there. My save threw it away. Run through the old code, the Pillow V5 test fixture shrank from 2726 to 2118 bytes, losing its 588 byte profile and 20 bytes of row padding, and its size field no longer matched. Those bytes are now kept and written back.

**Unknown flags were let through.** The payload header did not check the reserved flag bits or the payload type, so a file with the encrypted flag set would have been decoded as if it were plain bytes. Reserved bits, the compressed flag and types above 2 are now format errors, and the encrypted flag gives its own exit code.

**libpng trusted every chunk length.** This one the fuzzer found, while PNG support was being written. A 1156 byte PNG declared a text chunk of 2,113,929,251 bytes, and libpng allocated all of it before noticing the file was short, because it reads from memory through a stream and does not know how many bytes are left. The parser now walks the chunk lengths itself and refuses any chunk that runs past the end of the file before libpng sees it (`chunks_fit` in `src/pngfile.c`). A 10 minute run after the fix did 51,012,813 inputs with no crash.

The BMP and decode harnesses have found nothing. Their longest run, `make fuzz FUZZ_SECONDS=600`, did 32,172,401 inputs in 601 seconds. I take that as a sign the checks above hold, not as proof.

## Using it

```
git clone https://github.com/DiyorbekRasulov/stegversity.git && cd stegversity
make
build/release/steg encode --carrier carrier.png --file notes.pdf --output secret.png
build/release/steg decode --carrier secret.png
```

It takes 24 bit uncompressed BMP and 8 bit PNG (RGB, RGBA, grey or palette). ImageMagick (`sudo apt install imagemagick`) turns any other picture into one:

```
convert photo.jpg -alpha off -type TrueColor BMP3:carrier.bmp
```

The encoded image comes out in the carrier's format, unless `--output` ends in `.png` or `.bmp`, in which case the carrier is converted first, so `--carrier photo.png --output secret.bmp` works. A palette or grey PNG is written back as RGB, since changing low bits gives it colours its palette does not have. In a PNG with transparency, pixels whose alpha is 0 hold nothing, because editors and browsers often throw away the colour of a pixel nobody can see. Converting to BMP drops the alpha channel. 16 bit PNGs are refused with a hint to convert them, because cutting them to 8 bits would change every pixel.

```
build/release/steg capacity --carrier carrier.bmp --file notes.pdf
build/release/steg encode --carrier carrier.bmp --text "meet at noon" --output note.bmp
build/release/steg decode --carrier note.bmp
```

`capacity` prints how many bytes fit once the header and that file's name are in. For the 300 by 200 picture in the next section (`docs/carrier.png`, as a PNG or converted to BMP with the line above) that is 22478 bytes of text, or 22469 for a file called `notes.pdf`, since the name is stored too. Only the name's length matters, so the file does not have to exist yet.

`decode` prints a message to stdout exactly as it was hidden. A hidden file is written under its stored name in the current folder, unless you pass `--output path`.

The exit code says what went wrong: 1 bad arguments, 2 file error, 3 not a format this tool understands, 4 carrier too small, 5 wrong password, damaged encrypted data, nothing hidden under that password, or no encryption in this build, 6 out of memory, 7 the hidden data is damaged, 8 `detect` found signs of hidden data.

## Encryption

```
build/release/steg encode --carrier carrier.bmp --file notes.pdf --output secret.bmp --encrypt
build/release/steg decode --carrier secret.bmp --encrypt
```

`--encrypt` asks for a password twice with echo turned off when encoding, and once when decoding. For scripts, `--password-stdin` reads the password from the first line of stdin instead. It never comes from a command line argument, because anything in argv shows up in `ps` for every user on the machine and ends up in shell history.

`--encrypt` writes keyed mode (format version 2), which leaves nothing readable in the image without the password:

- The first 128 low bits hold a random 16 byte salt. Random bits look like any other low bit noise.
- Argon2id (libsodium's interactive limits) turns the password and salt into a master key, and libsodium's KDF splits that into an encryption key and a separate position key.
- Everything else, a sealed length block and then the usual 22 byte header, filename and payload, is encrypted with XChaCha20-Poly1305 and written in an order chosen by the position key. The order comes from a small Feistel network over the sample indices, so it costs no memory however big the image is, where shuffling an index array would take 288 MB for a 12 megapixel photo.

So there is no `STEG` magic, no visible length and no visible filename, and the bits are spread across the whole image instead of filling it from the bottom. Because of that, `decode` cannot tell on its own that an image needs a password, which is why it takes `--encrypt` too. A wrong password, damaged data and an image with nothing in it all give exit code 5 with `wrong password, damaged data, or nothing hidden`, and the tests check those messages are byte for byte the same. Saying "no data here" for one and "wrong password" for the other would tell an attacker which images are worth guessing passwords on. [docs/FORMAT.md](docs/FORMAT.md) has the layout byte for byte, including why the two blocks can use fixed nonces 0 and 1 (the key is new for every encode, because the salt is).

I did not write any of the cryptography. Argon2id, the KDF, SipHash for the Feistel rounds and the AEAD all come from libsodium (`src/crypto.c`). Images made with `--encrypt` before keyed mode existed (a plaintext header, then salt, nonce and ciphertext) still decode, and `tests/fixtures/v1_encrypted.bmp`, written by that older release, proves it.

Keyed mode costs 56 bytes of room (salt, length block and tag), which `capacity --encrypt` takes off. It is only built in when `pkg-config` finds libsodium (`sudo apt install libsodium-dev`). Without it `--help` says so on its last line, `encode --encrypt` and `decode --encrypt` are refused rather than quietly storing plaintext, and an old encrypted image exits with 5. The browser version is built without it.

## LSB matching

```
build/release/steg encode --carrier carrier.bmp --file notes.pdf --output secret.bmp --encrypt --method match
```

By default a bit goes in by setting the low bit of the byte. `--method match` leaves a byte alone when its low bit is already right, and otherwise steps it up or down by one at random (only up from 0, only down from 255). The low bit comes out the same, so `decode` reads it without being told. Each byte still moves by at most 1, but values now cross into the neighbouring pair half the time, and that is what chi-square and RS cannot see (numbers below). One step can change every bit of a byte, 0x80 to 0x7F for example, which `steg diff` counts as one changed byte with a delta of 1.

The up or down choice comes from libsodium: a fresh random key for a plain encode, and a third key split from the password in keyed mode. A build without libsodium refuses `--method match`. It works with or without `--encrypt`, but without it the plaintext header still gives the image away.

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

<p>
<img src="docs/carrier.png" width="300" alt="the carrier picture">
<img src="docs/change.png" width="300" alt="change map, black except a band of coloured noise along the bottom">
</p>

On the left is a 300 by 200 picture. On the right is what changed when I hid 6000 random bytes in it, made with `steg diff`: black means the byte is untouched, colour means its lowest bit flipped.

```
build/release/steg diff --original carrier.bmp --encoded secret.bmp --map change.bmp
```

For that picture, with the 6000 bytes in a file called `s.bin`, this printed 48216 bits written, which is (22 + 5 + 6000) times 8 for the header, the name and the data. It also printed 24076 of the 180000 pixel bytes changed (13.37%), with a max delta of 1 and no padding touched. That count changes from run to run because the data is random. About half the written bits change nothing, because the low bit of that byte already matched the bit being hidden.

The map also shows why this simple version is easy to catch. The data fills rows in order from the start of the pixel array, which in a normal BMP is the bottom row of the picture, and stops dead where the payload ends. Noise in the low bits that is random up to one row and perfectly smooth after it is exactly what statistical tests look for.

## Detecting it

`steg detect` is the other side: it looks at any BMP or PNG, made by this tool or not, and estimates whether its low bits hold data and how much.

```
build/release/steg detect --carrier suspect.bmp
build/release/steg detect --carrier suspect.bmp --json
build/release/steg detect --carrier suspect.bmp --scan scan.csv
```

It runs three tests, all in `src/detect.c`:

- **Signature.** It reads the first 22 bytes of low bits and checks for a valid `STEG` header. This finds every image this tool writes without `--encrypt`, because that header is stored in plaintext. Only this tool's own output, though, and never keyed mode.
- **Chi-square** (Westfeld and Pfitzmann, 1999). Writing random bits into the low bits moves a value only within its pair, 2k and 2k+1, so the counts of the two even out. The test measures how even they are and turns that into a p value with the chi-square distribution, which I compute with my own incomplete gamma function (series and continued fraction), checked against SciPy to 1e-10. A p near 1 means the pairs look evened out. `--scan` writes the p of the first 1%, 2%, ... 100% of the samples to a CSV. With sequential embedding, p stays high while the prefix is inside the message and falls after it, which gives a length estimate.
- **RS analysis** (Fridrich, Goljan and Du, 2001). It splits each colour channel into groups of 4 neighbouring pixels and checks whether flipping some low bits makes each group noisier or smoother. Those counts change in a predictable way as more low bits are replaced, and solving a quadratic gives an estimate of the fraction replaced, per channel and for all three together. I checked my C against a separate NumPy version of the same method on four photos, and every per channel rate matched to four decimal places.

On `tests/fixtures/photo.bmp`, a 256 by 256 crop of a public domain NASA photo, with 6000 random bytes hidden, the output was:

```
samples           196608 pixel bytes
signature         a valid steg header, 6027 hidden bytes
chi-square        p 0.5098 over 128 value pairs
prefix scan       looks embedded for the first 97% of samples, about 23838 bytes
rs rate           blue 0.252 green 0.311 red 0.234, combined 0.265
verdict           evidence of hidden data, a steg header is in the low bits
```

6027 bytes is 24.5% of the low bits, and RS said 26.5%. On this picture the prefix scan overshoots badly: the clean part's value pairs are only slightly uneven, so the p value takes most of the rest of the picture to fall below 0.5.

One picture does not say how often each test works, so `make eval` measures them on 300 photos from the DIV2K dataset, with thresholds picked on half of them and results reported on the other half. The full write-up is in [docs/DETECTION.md](docs/DETECTION.md). The short version:

- The signature check catches every sequential image this tool writes, with no false positives, because the header is plaintext. It catches none of the keyed ones.
- Without it, the best test is the prefix scan. With the threshold set to flag 5% of clean photos, it caught 99.3% of photos carrying 50% of capacity, 48.7% at 25% and 6.7% at 5%, so small payloads are close to invisible to it.
- RS ranks images well but is thrown off by a few heavily textured clean photos, one of which read 2.05. At the same 5% false positive rate it caught 92.7% at 50% and 7.3% at 5%.

Keyed mode was then measured on the same covers and payloads. It did what it was built for: the signature check went from 100% to 0%, and the prefix scan lost its length estimate (at 25% of capacity it caught 12.7% instead of 48.7%). RS did not get weaker. It is designed for randomly scattered LSB replacement, which is what keyed mode is, so at 50% of capacity it caught 100% of keyed images against 92.7% of sequential ones, and its median length error fell from 0.069 to 0.019. Scattering hides where the bits are, not that low bits were replaced.

LSB matching on top of keyed mode took that away too. At 50% of capacity, RS AUC fell from 0.988 to 0.500, and the built in verdict flagged 8.0% to 10.0% of matched images at every size, the same as its 8.7% false positive rate on clean photos. That means these four detectors are blind to it, not that it is undetectable. Detectors made for LSB matching exist, and I have not implemented any.

The verdict uses the thresholds from that run: chi-square p of at least 0.95, a prefix scan past 36%, or an RS estimate above 0.30. Together they flagged 8.7% of the clean photos they were scored on. Exit code 8 means evidence, 0 means none. RS cannot give an estimate when close to 100% of the low bits were replaced, because the quadratic flattens out there. Chi-square is the test that catches those images.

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

## Build and test

On Ubuntu or Debian:

```
sudo apt install build-essential pkg-config libcriterion-dev libsodium-dev libpng-dev valgrind
make
make test
make sanitize
```

`make test` runs 141 Criterion unit tests (108 in a build without libsodium) and then `tests/cli_test.sh`, which drives the real binary through encode, decode, capacity, diff, detect, encryption and PNG and checks every exit code. libpng is required, libsodium is optional. One unit test checks that reading past the end of an image aborts, so a line saying `Assertion ... failed` in the output is expected.

`make sanitize` runs all of that under AddressSanitizer and UndefinedBehaviorSanitizer, and `make memcheck` runs it under Valgrind. `make coverage` prints line coverage, which is 87.41% of the 2041 lines in `src/`. Most of what is missing is error handling for things that are hard to cause in a test, like a failed write or the terminal prompt.

```
sudo apt install clang libclang-rt-18-dev
make fuzz
```

`make fuzz` runs four libFuzzer harnesses, each for 60 seconds or as long as `FUZZ_SECONDS` says. `tests/fuzz_decode.c` feeds random bytes to the parser and the whole decode path, and `tests/fuzz_detect.c` feeds them to the parser and every detector. They are separate because detect reads every pixel several times, and sharing one harness would cut the decode fuzzer's speed to a small fraction of what it gets alone. `tests/fuzz_keyed.c` runs keyed decode on each input with a fixed key pair, then embeds a message into it with the same keys and checks it reads back, so the body path is reached on every image shape the fuzzer finds. It uses fixed keys rather than a password because Argon2id is slow on purpose and would leave the fuzzer a few inputs a second. `tests/fuzz_png.c` starts from the PNG fixtures, since a mutated BMP almost never turns into a PNG, and checks that every PNG the parser accepts writes back out and reads in again with the same pixels.

`make tidy` runs clang-tidy over `src/` with the checks in `.clang-tidy`, and `make bench` times encode, decode and detect in memory (results in [docs/BENCHMARKS.md](docs/BENCHMARKS.md)).

GitHub Actions runs every one of these on each push and pull request, and builds and tests once more without libsodium, see `.github/workflows/ci.yml`. CodeQL runs on every push and once a week. Pushing a `v*` tag builds a Linux binary with a `SHA256SUMS` file and a build provenance attestation, which `gh attestation verify steg-linux-x86_64 --repo DiyorbekRasulov/stegversity` checks.

## The web page

The [page](https://diyorbekrasulov.github.io/stegversity/) is TypeScript with Vite and no framework, in `web/`. It hides a message or a file, shows the change map at up to 16 times zoom, gets the data back out, and runs the detector on your own image or on four built in examples. The examples are all made from the same photo, and the detector catches two of them and misses the other two.

- **Nothing leaves the browser.** A Content-Security-Policy allows only the page's own scripts and the WebAssembly engine. There are no fonts, analytics or requests to other sites, and the browser test fails if the page makes one.
- **Hidden data is treated as hostile.** A decoded message is only ever set with `textContent`, and a stored filename the engine refuses becomes `hidden.bin`. The browser test hides `<img src=x onerror=alert(1)>` and checks that it shows up as text and nothing runs.
- **No passwords.** The page is built without libsodium, so it cannot do keyed mode, and it says so.
- **Small and fast.** The page's JavaScript is 9.3 KB gzipped against a 60 KB budget that CI enforces. The engine loads after first paint. Lighthouse scored it 100 for performance, accessibility and best practices on a local build, and CI checks at least 90, 95 and 95 on the live page.

It needs Node and [emsdk](https://emscripten.org/docs/getting_started/downloads.html). With them set up:

- `make wasm` builds the engine and the page into `build/web`, and `cd web && npm run dev` serves it with live reload.
- `make wasm-check` checks that the WebAssembly build and the native binary give byte identical BMPs, and PNGs with identical pixels (emscripten's zlib can compress the same rows differently), and that the native decoder reads what the browser wrote.
- `make web-test` checks the size budget and drives the built page in headless Chrome: the first run, the XSS check, unsafe filenames, over-capacity input, the detect examples, keyboard navigation of the tabs, and no sideways scrolling at 375, 768 and 1440 pixels wide.

CI builds the page with emsdk 7.0.2 and publishes it to GitHub Pages from `main`. `node web/scripts/record_demo.mjs build/web docs/demo.gif` re-records the GIF at the top, and `vhs docs/demo.tape` records a terminal one.

## Security and limits

[docs/THREAT_MODEL.md](docs/THREAT_MODEL.md) covers the assets, five kinds of adversary, the trust boundaries and the risks that remain, and links each mitigation to the code or test that implements it. [SECURITY.md](SECURITY.md) says how to report a bug. In short:

- Every header field, in the BMP and in the payload header, is checked before it is used to size an allocation or index into a buffer. PNG decoding is libpng's, but the image size is capped from the header before any pixels are decoded, and every chunk's length is checked against the file first, because libpng allocates whatever a chunk claims. The payload length is checked against what the image can hold before anything is allocated.
- The stored filename is never trusted. Without `--output`, decode refuses names like `../evil`, `.` or anything with a slash or a control character, and will not overwrite a file that already exists.
- LSB embedding is detectable. Plain sequential LSB like this does not hide that a message exists, it only hides it from someone who is not looking. `steg detect` above is the attack, and without `--encrypt` the plaintext header alone gives every image away.
- The attack and defense in three steps, measured on 300 photos at 50% of capacity ([docs/DETECTION.md](docs/DETECTION.md)):
  1. Plain encode: the plaintext header gives away 100% of images, and without it the prefix scan still catches 99.3%.
  2. `--encrypt` removes the header and scatters the bits, so the signature catches 0% and the prefix scan 32.0%. RS still catches 100%, because the low bits are still replaced.
  3. `--encrypt --method match` steps values by ±1 instead. RS AUC drops to 0.500, and the built in verdict flags 9.3%, against 8.7% of clean photos. All four detectors here are blind to it, but detectors built for LSB matching exist.
- Without `--encrypt`, anyone who runs this tool on the image gets the data.
- `--encrypt` hides what the message says, how long it is, its filename, and that this tool made the image. It does not hide that low bits were replaced. RS finds keyed images at 50% of capacity as reliably as sequential ones, see [docs/DETECTION.md](docs/DETECTION.md). Small payloads are much harder to find.
- Images encrypted before keyed mode still have a plaintext header with the length and the original filename, for example `notes.pdf`. Encoding them again with the current version fixes that.
- A weak password can still be guessed. Argon2id makes each guess slow and memory hungry, it does not make a short password safe.
- Only 24 bit uncompressed BMP and 8 bit PNG are supported.
- A PNG comes out with only its pixels. Text, EXIF, colour profile and every other extra chunk are dropped, and libpng adds an sRGB chunk. A photo that used to carry camera metadata and suddenly has none is a clue in itself.
- Anything that re-saves the image with compression or edits the pixels destroys the hidden data. Converting to JPEG and back will, cropping will, and so will most image editors.
- The CRC catches accidental damage, not someone deliberately changing the data.

## Future work

- **Fewer changes per bit.** Matrix embedding or syndrome-trellis codes carry the same message with fewer changed bytes, which is the standard next step past LSB matching.
- **A detector for LSB matching**, so the last row of the table above has something to beat.
- **Passwords in the browser**, by building libsodium with emscripten.
- **More carriers**, such as WAV audio samples.

## Layout

```
src/main.c      the command line interface, the only file that knows about paths
src/steg.c      encode, decode and capacity, ties the other pieces together
src/image.c     BMP parsing and writing with every header check, and converting between formats
src/pngfile.c   PNG reading and writing through libpng, size caps and the transparent pixel list
src/format.c    writes and validates the 22 byte payload header
src/crypto.c    the libsodium calls, key derivation, encryption and wiping keys
src/keyed.c     keyed mode, the salt, the feistel permutation and the sealed blocks
src/encode.c    writes bits into the low bit of each pixel byte, by replacing or by matching
src/decode.c    reads them back
src/diff.c      compares an original and an encoded image, makes the change map
src/detect.c    steganalysis, the signature check, chi-square with its prefix scan, and RS
eval/           make eval, downloads the covers, runs encode and detect, writes DETECTION.md
src/fileio.c    reading and writing whole files
src/utils.c     little endian helpers, CRC32, bit helpers
src/status.c    the status codes and their messages
web/            wasm_api.c, the page in TypeScript, its examples and browser tests
bench/          make bench, and the same encode timed in WebAssembly
tests/          unit tests, the cli test script, fixtures and the fuzz harnesses
docs/           FORMAT.md, DETECTION.md, THREAT_MODEL.md, BENCHMARKS.md and the pictures
```

## License

MIT, see `LICENSE`.
