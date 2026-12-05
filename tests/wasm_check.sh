#!/bin/sh
#
# checks that the webassembly build and the native binary agree, the
# same carrier and payload have to give byte identical bmps and pngs
# with identical pixels, and the native decoder has to read what the
# wasm build wrote
#
# usage: tests/wasm_check.sh path/to/steg path/to/make_bmp web/public/engine/steg.js

set -eu

STEG="$1"
MAKE_BMP="$2"
GLUE="$3"

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# an odd width so row padding is part of it
"$MAKE_BMP" 301 77 "$work/carrier.bmp"
head -c 5000 /dev/urandom > "$work/secret.bin"

"$STEG" encode --carrier "$work/carrier.bmp" --text "meet at noon" --output "$work/native_text.bmp"
node tests/wasm_encode.mjs "$GLUE" "$work/carrier.bmp" "$work/wasm_text.bmp" text "meet at noon"
cmp "$work/native_text.bmp" "$work/wasm_text.bmp"
echo "ok    text payload, wasm and native images are byte identical"

"$STEG" encode --carrier "$work/carrier.bmp" --file "$work/secret.bin" --output "$work/native_file.bmp"
node tests/wasm_encode.mjs "$GLUE" "$work/carrier.bmp" "$work/wasm_file.bmp" file "$work/secret.bin" secret.bin
cmp "$work/native_file.bmp" "$work/wasm_file.bmp"
echo "ok    file payload, wasm and native images are byte identical"

"$STEG" decode --carrier "$work/wasm_file.bmp" --output "$work/back.bin"
cmp "$work/secret.bin" "$work/back.bin"
echo "ok    native decode gets the file back out of the wasm image"

for fixture in tests/fixtures/*.bmp; do
    "$STEG" encode --carrier "$fixture" --text "fixture check" --output "$work/native_fixture.bmp"
    node tests/wasm_encode.mjs "$GLUE" "$fixture" "$work/wasm_fixture.bmp" text "fixture check"
    cmp "$work/native_fixture.bmp" "$work/wasm_fixture.bmp"
done
echo "ok    every fixture encodes the same in wasm and native"

# emscripten links its own zlib, which may compress the same rows to
# different bytes than the system one, so a png only has to match
# pixel for pixel, steg diff checks the rgb bytes and the alpha
for fixture in tests/fixtures/rgb.png tests/fixtures/rgba.png tests/fixtures/palette.png; do
    "$STEG" encode --carrier "$fixture" --text "fixture check" --output "$work/native_fixture.png"
    node tests/wasm_encode.mjs "$GLUE" "$fixture" "$work/wasm_fixture.png" text "fixture check"
    if ! cmp -s "$work/native_fixture.png" "$work/wasm_fixture.png"; then
        "$STEG" diff --original "$work/native_fixture.png" --encoded "$work/wasm_fixture.png" \
            | grep -q "^bytes changed     0 "
    fi
    "$STEG" decode --carrier "$work/wasm_fixture.png" | grep -q "fixture check"
done
echo "ok    every png fixture gives the same pixels in wasm and native"

echo "all wasm checks passed"
