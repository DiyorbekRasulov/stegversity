#!/bin/sh
#
# makes the pictures behind the detect tab's example buttons, all from
# tests/fixtures/photo.bmp, a public domain nasa photo, with half of
# what keyed mode can hold filled with random bytes
#
# the keyed ones use the password "example", so anyone can check them
# with steg decode --encrypt, the salt is random, so every run gives
# different files that detect the same way
#
# usage, from the top of the repo after make: sh web/scripts/make_examples.sh

set -eu

STEG=build/release/steg
PHOTO=tests/fixtures/photo.bmp
OUT=web/public/examples

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

capacity=$("$STEG" capacity --carrier "$PHOTO" --file random.bin --encrypt)
head -c $((capacity / 2)) /dev/urandom > "$work/random.bin"

cp "$PHOTO" "$OUT/clean.bmp"
"$STEG" encode --carrier "$PHOTO" --file "$work/random.bin" --output "$OUT/plain.bmp"
echo example | "$STEG" encode --carrier "$PHOTO" --file "$work/random.bin" \
    --output "$OUT/keyed.bmp" --encrypt --password-stdin
echo example | "$STEG" encode --carrier "$PHOTO" --file "$work/random.bin" \
    --output "$OUT/matched.bmp" --encrypt --password-stdin --method match
