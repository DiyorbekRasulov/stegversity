# Threat model

What this tool protects, against whom, and where it stops. Every mitigation names the code or test that implements it.

## Assets

1. **The secret payload.** The message or file, and its filename.
2. **The fact that a payload exists.** Steganography is only worth anything if this stays hidden.
3. **The password.** Used for keyed mode.
4. **The user's machine.** `steg decode`, `steg detect` and the web page all parse image files that someone else made. A hostile file must not be able to crash the parser, corrupt memory or write files where it shouldn't.

## Adversaries

### 1. A casual observer looking at the image

**Defeated.** Changing the lowest bit of a colour byte moves it by one step out of 256, and `steg diff` measures the largest change as exactly 1.

- The CLI check `diff max delta is 1` ([tests/cli_test.sh](../tests/cli_test.sh)) and `counts_match_an_independent_count` ([tests/test_diff.c](../tests/test_diff.c)).
- `encoding_only_changes_low_bits_of_pixel_bytes` ([tests/test_bmp.c](../tests/test_bmp.c)).

### 2. An analyst with steganalysis tools

**Partly defeated, depending on the mode.** These figures come from [DETECTION.md](DETECTION.md), measured on 300 photos at 50% of capacity:

| mode | what catches it |
|---|---|
| plain | The plaintext header gives away 100% of images. Without it, the prefix scan still catches 99.3%. |
| `--encrypt` | The signature catches 0% and the prefix scan 32.0%. RS still catches 100%. |
| `--encrypt --method match` | RS AUC is 0.500, chance. The verdict flags 9.3% of images, against 8.7% of clean ones. |

Mitigations:

- **No header to find.** Keyed mode removes the plaintext header: `keyed_embed` in [src/keyed.c](../src/keyed.c), tested by `no_magic_anywhere_in_plain_order` in [tests/test_keyed.c](../tests/test_keyed.c).
- **No edge to find.** The bits are scattered by a keyed Feistel permutation. That is tested by `positions_spread_evenly` and `a_short_message_reaches_every_part_of_the_image`.
- **No pairs of values for RS to measure.** LSB matching steps a byte by ±1: `embed_bit` in [src/encode.c](../src/encode.c), with the tests in [tests/test_encode.c](../tests/test_encode.c).

Residual risk: detectors built for LSB matching exist, and none of them are implemented here. Large payloads are always easier to find than small ones.

### 3. An active warden who re-encodes, resizes or recompresses the image

**Not defeated.** Any of those destroys the payload. The format has no error correction and makes no attempt to survive edits.

- Damage is detected rather than misread: the CRC check in `steg_decode` ([src/steg.c](../src/steg.c)) and `every_truncation_is_an_error` ([tests/test_steg.c](../tests/test_steg.c)).
- In keyed mode the AEAD tag does the same job: `every_written_bit_is_covered_by_a_tag` ([tests/test_keyed.c](../tests/test_keyed.c)).

### 4. An attacker who crafts a malicious carrier to attack the decoder

**Mitigated, and tested continuously.**

- **Size caps before any allocation.**
  - `read_file` refuses files over 64 MB ([src/fileio.c](../src/fileio.c), `refuses_a_file_over_the_limit` in [tests/test_fileio.c](../tests/test_fileio.c)).
  - BMP sides are capped at 65535 ([src/image.c](../src/image.c), `dimension_cap_is_65535`).
  - A PNG's decoded size is capped before any pixels are decoded (`png_parse` in [src/pngfile.c](../src/pngfile.c), `declared_sizes_over_the_cap_are_refused_before_decoding` in [tests/test_png.c](../tests/test_png.c)).
- **Every header field checked before use.**
  - `bmp_parse` in [src/image.c](../src/image.c) and its tests in [tests/test_bmp.c](../tests/test_bmp.c): compression, planes, bit depth, DIB header size, pixel offset and truncation.
  - `format_parse_header` in [src/format.c](../src/format.c), with `huge_length_is_rejected` and `rejects_reserved_flag_bits` in [tests/test_format.c](../tests/test_format.c).
- **libpng's own allocations bounded.**
  - `chunks_fit` in [src/pngfile.c](../src/pngfile.c) refuses any chunk longer than the file, before libpng sees it. The PNG fuzzer found a 1 KB file that made libpng try to allocate 2 GB.
  - Tested by `a_chunk_longer_than_the_file_is_refused` in [tests/test_png.c](../tests/test_png.c).
- **Fuzzing.** Four libFuzzer harnesses run under ASan and UBSan: [tests/fuzz_decode.c](../tests/fuzz_decode.c), [tests/fuzz_detect.c](../tests/fuzz_detect.c), [tests/fuzz_keyed.c](../tests/fuzz_keyed.c) and [tests/fuzz_png.c](../tests/fuzz_png.c). Each runs for 60 seconds on every push.
- **Sanitizers and Valgrind.** The whole test suite runs under both in CI ([.github/workflows/ci.yml](../.github/workflows/ci.yml)).
- **Static analysis.** CodeQL and clang-tidy run on every push ([.github/workflows/codeql.yml](../.github/workflows/codeql.yml), [.clang-tidy](../.clang-tidy)).

Residual risk: libpng and libsodium are trusted and are not fuzzed by this project. A bug in either is outside these mitigations.

### 5. An attacker who has the image and guesses passwords offline

**Slowed, not stopped.**

- **Each guess is expensive.** Argon2id with libsodium's interactive limits takes 35 to 42 ms and 64 MiB per guess on the machine in [BENCHMARKS.md](BENCHMARKS.md): `derive_key` in [src/crypto.c](../src/crypto.c).
- **No precomputation.** A random salt for every encode rules out precomputed tables: `every_encode_uses_a_new_salt` in [tests/test_keyed.c](../tests/test_keyed.c).
- **No oracle.** A wrong password and an image with nothing hidden give the same exit code and message, so a guess learns nothing beyond "not this one": `wrong_password_and_no_data_give_the_same_answer` in [tests/test_keyed.c](../tests/test_keyed.c).

Residual risk: a short or common password falls to a dictionary attack anyway. Argon2id raises the cost of each guess. It does not reduce how many guesses a weak password needs.

## Trust boundaries

| boundary | what crosses it | mitigation |
|---|---|---|
| File input | Any bytes, from anyone | Adversary 4 above |
| Stored filename | A name chosen by whoever made the image | `steg_name_is_safe` in [src/steg.c](../src/steg.c) refuses `..`, `.`, slashes and control characters (`unsafe_names` in [tests/test_steg.c](../tests/test_steg.c)). `write_new_file` in [src/fileio.c](../src/fileio.c) opens with `"wbx"`, so it never overwrites. |
| The web page | A decoded message is attacker controlled text | It is only ever set with `textContent` ([web/src/main.ts](../web/src/main.ts)). An unsafe stored name becomes `hidden.bin`. The page sets a Content-Security-Policy and makes no outside requests. The browser test hides `<img src=x onerror=alert(1)>` and checks nothing runs ([web/scripts/e2e.mjs](../web/scripts/e2e.mjs)). |
| Password entry | The password | Echo is turned off on a terminal (`read_password` in [src/main.c](../src/main.c)). The password and the derived keys are wiped after use with `crypto_wipe`, in [src/main.c](../src/main.c) and [src/steg.c](../src/steg.c). |

## Known residual risks

- **Old encrypted images have a plaintext header.** Images made with `--encrypt` before keyed mode (format version 1) still show the length and the original filename. Encoding again with the current version fixes it.
- **The v1 encrypted flag is not authenticated.** Clearing the encrypted flag in a v1 header makes decode return the ciphertext as if it were the data, without an error. This is described in [FORMAT.md](FORMAT.md). It reveals nothing without the password, and keyed mode has no such flag.
- **Stripped PNG metadata is a clue.** A re-saved PNG keeps only its pixels. A photo that used to carry EXIF, text or a colour profile and suddenly has none stands out ([FORMAT.md](FORMAT.md)).
- **Carrier reuse gives everything away.** Anyone with both the original and the encoded copy can compare them and see exactly which bytes changed. `steg diff` is literally that attack. Never publish the original.
- **No defence against an active warden** (adversary 3).
- **A plain encode is readable by anyone.** Without `--encrypt`, anyone who runs this tool on the image gets the data.

## Out of scope

- Robust watermarking, or surviving any edit to the image.
- Lossy carriers such as JPEG.
- Side channels such as timing, power or memory access patterns on the machine doing the encoding.
- Deniability. There is one password and one payload, with no decoy.
- Protecting a machine that is already compromised, or a password that has already leaked.
- The security of libsodium, libpng, zlib and the browser itself.
