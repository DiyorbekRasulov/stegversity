#!/bin/sh
#
# downloads the div2k training set, takes a 512 x 512 crop from the
# centre of the first 300 pictures, and saves each one as a 24 bit bmp
#
# usage: sh eval/fetch_covers.sh [covers folder]
#
# the folder defaults to build/eval/covers, the zip is about 3.5 gb and
# is kept next to it so a second run does not download it again
#
# the source pngs are checked against eval/div2k_train_hr.sha256, so a
# changed or damaged download stops here instead of quietly giving
# different numbers, the crops are made with imagemagick, and their own
# hashes are written to covers.sha256 in the folder for anyone who wants
# to compare runs

set -eu

COVERS="${1:-build/eval/covers}"
COUNT=300
URL="https://data.vision.ee.ethz.ch/cvl/DIV2K/DIV2K_train_HR.zip"
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(dirname "$COVERS")"
ZIP="$ROOT/DIV2K_train_HR.zip"
SRC="$ROOT/DIV2K_train_HR"

for tool in curl unzip convert sha256sum; do
    command -v "$tool" >/dev/null || {
        echo "error: fetch_covers.sh needs $tool, on ubuntu: sudo apt install curl unzip imagemagick coreutils" >&2
        exit 1
    }
done

mkdir -p "$COVERS"

if [ ! -f "$ZIP" ]; then
    echo "downloading $URL"
    curl -fL --retry 3 -o "$ZIP.part" "$URL"
    mv "$ZIP.part" "$ZIP"
fi

# the first COUNT pictures by name, 0001.png to 0300.png, only those
# are unzipped since the other 500 would take another 4 gb of disk
names=$(unzip -Z1 "$ZIP" | grep '\.png$' | sort | head -n "$COUNT" | sed 's#.*/##')

for name in $names; do
    if [ ! -f "$SRC/$name" ]; then
        unzip -q -o "$ZIP" "DIV2K_train_HR/$name" -d "$ROOT"
    fi
done

if [ -f "$HERE/div2k_train_hr.sha256" ]; then
    (cd "$SRC" && sha256sum -c --quiet "$HERE/div2k_train_hr.sha256") || {
        echo "error: the div2k pngs do not match eval/div2k_train_hr.sha256" >&2
        exit 1
    }
else
    # first run ever, record what we got so later runs can be checked
    (cd "$SRC" && sha256sum $names) > "$HERE/div2k_train_hr.sha256"
    echo "wrote eval/div2k_train_hr.sha256, commit it"
fi

for name in $names; do
    out="$COVERS/${name%.png}.bmp"

    if [ ! -f "$out" ]; then
        # -alpha off and BMP3 give the plain 24 bit bmp steg reads
        convert "$SRC/$name" -gravity center -crop 512x512+0+0 +repage \
            -alpha off -type TrueColor "BMP3:$out"
    fi
done

(cd "$COVERS" && sha256sum *.bmp) > "$COVERS/covers.sha256"

echo "$(ls "$COVERS"/*.bmp | wc -l) covers in $COVERS"
