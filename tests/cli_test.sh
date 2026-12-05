#!/bin/sh
#
# runs the real steg binary the way a user would and checks the
# results and the exit codes
#
# usage: tests/cli_test.sh path/to/steg path/to/make_bmp
#
# set RUN to put something in front of every steg call, the memcheck
# target sets it to valgrind with an exit code of 99 for any error, so
# a leak shows up here as the wrong exit code

set -u

# made absolute because the script changes folder partway through
STEG="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
MAKE_BMP="$(cd "$(dirname "$2")" && pwd)/$(basename "$2")"
RUN="${RUN:-}"

# a real photo for detect, found next to this script
FIXTURES="$(cd "$(dirname "$0")" && pwd)/fixtures"
PHOTO="$FIXTURES/photo.bmp"

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

failures=0

# check name expected_exit_code command and arguments
check() {
    name="$1"
    expected="$2"
    shift 2

    "$@" > "$work/stdout" 2> "$work/stderr"
    actual=$?

    if [ "$actual" -eq "$expected" ]; then
        echo "ok    $name"
    else
        echo "FAIL  $name, expected exit $expected and got $actual"
        sed 's/^/      /' "$work/stderr"
        failures=$((failures + 1))
    fi
}

# check_input name expected_exit_code input command and arguments
# the same as check, with input sent to the command as one line of stdin
check_input() {
    name="$1"
    expected="$2"
    input="$3"
    shift 3

    printf '%s\n' "$input" | "$@" > "$work/stdout" 2> "$work/stderr"
    actual=$?

    if [ "$actual" -eq "$expected" ]; then
        echo "ok    $name"
    else
        echo "FAIL  $name, expected exit $expected and got $actual"
        sed 's/^/      /' "$work/stderr"
        failures=$((failures + 1))
    fi
}

# expect name command, passes when the command succeeds
expect() {
    name="$1"
    shift

    if "$@"; then
        echo "ok    $name"
    else
        echo "FAIL  $name"
        failures=$((failures + 1))
    fi
}

"$MAKE_BMP" 200 150 "$work/carrier.bmp" || exit 1
"$MAKE_BMP" 4 4 "$work/tiny.bmp" || exit 1
"$MAKE_BMP" 64 64 "$work/evil.bmp" "../evil" || exit 1
"$MAKE_BMP" 64 64 "$work/dots.bmp" ".." || exit 1

# 9000 random bytes must come back identical
head -c 9000 /dev/urandom > "$work/secret.bin"

check "encode a 9000 byte file" 0 \
    $RUN "$STEG" encode --carrier "$work/carrier.bmp" --file "$work/secret.bin" --output "$work/encoded.bmp"
check "decode it with --output" 0 \
    $RUN "$STEG" decode --carrier "$work/encoded.bmp" --output "$work/recovered.bin"
expect "recovered file is byte identical" cmp -s "$work/secret.bin" "$work/recovered.bin"

# without --output the stored name is used, in the current folder
mkdir "$work/out"
cd "$work/out" || exit 1

check "decode under the stored name" 0 \
    $RUN "$STEG" decode --carrier "$work/encoded.bmp"
expect "stored name file is byte identical" cmp -s "$work/secret.bin" "$work/out/secret.bin"
check "a second decode will not overwrite it" 2 \
    $RUN "$STEG" decode --carrier "$work/encoded.bmp"

# a stored name that climbs out of the folder is refused and nothing is written
check "stored name ../evil is refused" 1 \
    $RUN "$STEG" decode --carrier "$work/evil.bmp"
expect "nothing written outside the folder" test ! -e "$work/evil"
check "stored name .. is refused" 1 \
    $RUN "$STEG" decode --carrier "$work/dots.bmp"
check "but --output still works on it" 0 \
    $RUN "$STEG" decode --carrier "$work/evil.bmp" --output "$work/evil_payload.bin"

cd "$work" || exit 1

# text goes to stdout exactly, with nothing added
check "encode text" 0 \
    $RUN "$STEG" encode --carrier "$work/carrier.bmp" --text "meet at the library" --output "$work/text.bmp"
check "decode text" 0 \
    $RUN "$STEG" decode --carrier "$work/text.bmp"
expect "text comes back exactly" test "$(cat "$work/stdout")" = "meet at the library"

# exactly the capacity steg reports for this file name fits, one more does not
capacity=$("$STEG" capacity --carrier "$work/carrier.bmp" --file "$work/full.bin") || exit 1
head -c "$capacity" /dev/urandom > "$work/full.bin"
head -c $((capacity + 1)) /dev/urandom > "$work/over.bin"

check "a file exactly at capacity fits" 0 \
    $RUN "$STEG" encode --carrier "$work/carrier.bmp" --file "$work/full.bin" --output "$work/full.bmp"
check "and comes back" 0 \
    $RUN "$STEG" decode --carrier "$work/full.bmp" --output "$work/full_back.bin"
expect "full file is byte identical" cmp -s "$work/full.bin" "$work/full_back.bin"
check "one byte over capacity exits 4" 4 \
    $RUN "$STEG" encode --carrier "$work/carrier.bmp" --file "$work/over.bin" --output "$work/over.bmp"
expect "nothing written when it does not fit" test ! -e "$work/over.bmp"

# every other error path, each with its own exit code
check "decode a clean image" 3 $RUN "$STEG" decode --carrier "$work/carrier.bmp"
check "carrier too small for the header" 4 \
    $RUN "$STEG" encode --carrier "$work/tiny.bmp" --text "x" --output "$work/tiny_out.bmp"
check "missing carrier" 2 $RUN "$STEG" decode --carrier "$work/does_not_exist.bmp"
check "not a bmp" 3 $RUN "$STEG" decode --carrier "$work/secret.bin"
check "no command" 1 $RUN "$STEG"
check "unknown command" 1 $RUN "$STEG" explode --carrier "$work/carrier.bmp"
check "no carrier" 1 $RUN "$STEG" decode
check "text and file together" 1 \
    $RUN "$STEG" encode --carrier "$work/carrier.bmp" --text a --file "$work/secret.bin" --output "$work/x.bmp"
check "encode with no output" 1 $RUN "$STEG" encode --carrier "$work/carrier.bmp" --text a
check "help" 0 $RUN "$STEG" --help

# flips one carrier byte in place, flip_byte file offset mask
flip_byte() {
    old=$(od -An -tu1 -j "$2" -N1 "$1" | tr -d ' ')
    new=$((old ^ $3))
    printf "\\$(printf %o "$new")" | dd of="$1" bs=1 seek="$2" conv=notrunc 2>/dev/null
}

# 32 pixels wide has no row padding, so hidden bit n sits in file byte 54 + n
"$MAKE_BMP" 32 32 "$work/small.bmp" || exit 1
"$STEG" encode --carrier "$work/small.bmp" --text "attack at dawn" --output "$work/damaged.bmp" 2>/dev/null
cp "$work/damaged.bmp" "$work/locked.bmp"

# the first payload bit comes right after the 22 byte header
flip_byte "$work/damaged.bmp" $((54 + 22 * 8)) 1
check "a damaged payload exits 7" 7 $RUN "$STEG" decode --carrier "$work/damaged.bmp"
expect "and prints nothing" test ! -s "$work/stdout"

# the encrypted flag is the lowest bit of header byte 5, hidden bit 5 * 8 + 7
flip_byte "$work/locked.bmp" $((54 + 5 * 8 + 7)) 1

# the build with libsodium and the build without it behave differently
# here, --help says which one this is
if "$STEG" --help | grep -q "this build has encryption"; then
    check_input "encrypted file round trip" 0 "hunter2" \
        $RUN "$STEG" encode --carrier "$work/carrier.bmp" --file "$work/secret.bin" \
        --output "$work/sealed.bmp" --encrypt --password-stdin
    check_input "decrypt with the right password" 0 "hunter2" \
        $RUN "$STEG" decode --carrier "$work/sealed.bmp" --output "$work/opened.bin" --password-stdin
    expect "decrypted file is identical" cmp -s "$work/secret.bin" "$work/opened.bin"

    check_input "encrypted text" 0 "two words" \
        $RUN "$STEG" encode --carrier "$work/carrier.bmp" --text "meet at noon" \
        --output "$work/sealed_text.bmp" --encrypt --password-stdin
    check_input "decrypt the text" 0 "two words" \
        $RUN "$STEG" decode --carrier "$work/sealed_text.bmp" --password-stdin
    expect "text comes back exactly" test "$(cat "$work/stdout")" = "meet at noon"

    check_input "wrong password exits 5" 5 "hunter3" \
        $RUN "$STEG" decode --carrier "$work/sealed.bmp" --output "$work/nope.bin" --password-stdin
    expect "with the password message" grep -q "wrong password, damaged data, or nothing hidden" "$work/stderr"
    expect "and writes nothing" test ! -e "$work/nope.bin"
    cp "$work/stderr" "$work/wrong_password.txt"

    # a carrier with nothing in it has to answer exactly like a wrong password
    check_input "nothing hidden with a password exits 5" 5 "hunter2" \
        $RUN "$STEG" decode --carrier "$work/carrier.bmp" --output "$work/nope.bin" --password-stdin
    expect "with the same message as a wrong password" cmp -s "$work/stderr" "$work/wrong_password.txt"

    # keyed images keep the salt in the first 128 low bits, so this changes the key
    cp "$work/sealed.bmp" "$work/tampered.bmp"
    flip_byte "$work/tampered.bmp" $((54 + 3)) 1
    check_input "a changed salt bit exits 5" 5 "hunter2" \
        $RUN "$STEG" decode --carrier "$work/tampered.bmp" --output "$work/nope.bin" --password-stdin

    check "without a password a keyed image reads as no data" 3 \
        $RUN "$STEG" decode --carrier "$work/sealed.bmp" --output "$work/nope.bin"
    # the exit code depends on the statistics, only the signature line is checked
    "$STEG" detect --carrier "$work/sealed.bmp" > "$work/detect_keyed.txt" 2>/dev/null
    expect "detect finds no signature in a keyed image" \
        grep -q "^signature         none$" "$work/detect_keyed.txt"
    check "decode --encrypt with no terminal" 1 \
        $RUN "$STEG" decode --carrier "$work/sealed.bmp" --output "$work/nope.bin" --encrypt

    # written by --encrypt before keyed mode existed, it has to keep opening
    check_input "a version 1 encrypted image still decodes" 0 "hunter2" \
        $RUN "$STEG" decode --carrier "$FIXTURES/v1_encrypted.bmp" --password-stdin
    expect "with its message" test "$(cat "$work/stdout")" = "written by version 1"
    check_input "an empty password is refused" 1 "" \
        $RUN "$STEG" encode --carrier "$work/carrier.bmp" --text a --output "$work/enc.bmp" \
        --encrypt --password-stdin
    expect "nothing written for an empty password" test ! -e "$work/enc.bmp"
    check_input "--password-stdin needs --encrypt" 1 "hunter2" \
        $RUN "$STEG" encode --carrier "$work/carrier.bmp" --text a --output "$work/enc.bmp" \
        --password-stdin
    check_input "a plain file still decodes with --password-stdin" 0 "hunter2" \
        $RUN "$STEG" decode --carrier "$work/encoded.bmp" --output "$work/plain_again.bin" \
        --password-stdin

    # lsb matching, plain and keyed, decode needs no option to read either
    check "encode --method match" 0 \
        $RUN "$STEG" encode --carrier "$work/carrier.bmp" --text "matched words" \
        --output "$work/matched.bmp" --method match
    check "decode a matched image" 0 $RUN "$STEG" decode --carrier "$work/matched.bmp"
    expect "matched text comes back exactly" test "$(cat "$work/stdout")" = "matched words"
    check "diff a matched image" 0 \
        $RUN "$STEG" diff --original "$work/carrier.bmp" --encoded "$work/matched.bmp"
    expect "matching moves no byte by more than 1" grep -q "max delta         1" "$work/stdout"
    check_input "encode --encrypt --method match" 0 "hunter2" \
        $RUN "$STEG" encode --carrier "$work/carrier.bmp" --file "$work/secret.bin" \
        --output "$work/sealed_matched.bmp" --encrypt --password-stdin --method match
    check_input "decode a keyed matched image" 0 "hunter2" \
        $RUN "$STEG" decode --carrier "$work/sealed_matched.bmp" --output "$work/opened_matched.bin" \
        --password-stdin
    expect "keyed matched file is identical" cmp -s "$work/secret.bin" "$work/opened_matched.bin"
    check "encode --method replace is the default spelled out" 0 \
        $RUN "$STEG" encode --carrier "$work/carrier.bmp" --text a --output "$work/replaced.bmp" \
        --method replace
    check "an unknown --method is refused" 1 \
        $RUN "$STEG" encode --carrier "$work/carrier.bmp" --text a --output "$work/nope.bmp" --method flip
    expect "and nothing is written" test ! -e "$work/nope.bmp"
    check "--method only goes with encode" 1 \
        $RUN "$STEG" decode --carrier "$work/matched.bmp" --method match

    # the flag says encrypted but 14 bytes cannot hold salt, nonce and tag
    check_input "an encrypted flag on a plain payload exits 5" 5 "hunter2" \
        $RUN "$STEG" decode --carrier "$work/locked.bmp" --password-stdin
else
    check "encode refuses --encrypt instead of hiding plaintext" 1 \
        $RUN "$STEG" encode --carrier "$work/carrier.bmp" --text a --output "$work/enc.bmp" --encrypt
    expect "nothing written for --encrypt" test ! -e "$work/enc.bmp"
    check "an encrypted payload exits 5" 5 $RUN "$STEG" decode --carrier "$work/locked.bmp"
    expect "with the libsodium message" grep -q "rebuild with libsodium" "$work/stderr"
    check "encode refuses --method match without libsodium" 1 \
        $RUN "$STEG" encode --carrier "$work/carrier.bmp" --text a --output "$work/enc.bmp" --method match
    expect "nothing written for --method match" test ! -e "$work/enc.bmp"
    check "decode --encrypt refuses without libsodium" 5 \
        $RUN "$STEG" decode --carrier "$work/locked.bmp" --encrypt
fi

# diff between the carrier and its encoded copy, the map has to be a bmp
# of the same size, and an unrelated image is refused
check "diff the 9000 byte encode" 0 \
    $RUN "$STEG" diff --original "$work/carrier.bmp" --encoded "$work/encoded.bmp" --map "$work/map.bmp"
expect "diff found the header" grep -q "bits written      72256$" "$work/stdout"
expect "diff max delta is 1" grep -q "max delta         1" "$work/stdout"
expect "diff touched no padding" grep -q "padding touched   0" "$work/stdout"
expect "map is the same size as the carrier" \
    test "$(wc -c < "$work/map.bmp")" -eq "$(wc -c < "$work/carrier.bmp")"
check "the map is a bmp steg can read" 0 $RUN "$STEG" capacity --carrier "$work/map.bmp"
check "diff refuses images of different sizes" 3 \
    $RUN "$STEG" diff --original "$work/carrier.bmp" --encoded "$work/tiny.bmp"
check "diff needs both images" 1 $RUN "$STEG" diff --original "$work/carrier.bmp"

# detect on a clean photo, on our own output, and on things it should refuse
check "detect calls the clean photo clean" 0 $RUN "$STEG" detect --carrier "$PHOTO"
expect "with a no evidence verdict" grep -q "^verdict           no evidence" "$work/stdout"
check "detect flags the 9000 byte encode with exit 8" 8 \
    $RUN "$STEG" detect --carrier "$work/encoded.bmp"
expect "because of its header" grep -q "a valid steg header, 9032 hidden bytes" "$work/stdout"
check "detect --json" 8 $RUN "$STEG" detect --carrier "$work/encoded.bmp" --json
expect "json says evidence by signature" grep -q '"reason": "signature"' "$work/stdout"
check "detect --scan writes a csv" 0 $RUN "$STEG" detect --carrier "$PHOTO" --scan "$work/scan.csv"
expect "a header and 100 steps" test "$(wc -l < "$work/scan.csv")" -eq 101
check "detect on a 4 by 4 image" 0 $RUN "$STEG" detect --carrier "$work/tiny.bmp"
check "detect on something that is not a bmp" 3 $RUN "$STEG" detect --carrier "$work/secret.bin"
check "detect on a missing file" 2 $RUN "$STEG" detect --carrier "$work/no_such.bmp"
check "detect needs --carrier" 1 $RUN "$STEG" detect --json
check "detect refuses --text" 1 $RUN "$STEG" detect --carrier "$PHOTO" --text a
check "--json only goes with detect" 1 $RUN "$STEG" capacity --carrier "$PHOTO" --json
check "--scan to a folder that does not exist" 2 \
    $RUN "$STEG" detect --carrier "$PHOTO" --scan "$work/nope/scan.csv"

# png carriers, the output keeps the carrier's format unless --output names the other one
check "capacity of an rgba png" 0 $RUN "$STEG" capacity --carrier "$FIXTURES/rgba.png"
expect "only the 40 visible columns count" test "$(cat "$work/stdout")" = "458"
check "encode into a png" 0 \
    $RUN "$STEG" encode --carrier "$FIXTURES/rgba.png" --text "inside a png" --output "$work/out.png"
expect "the output is a png" test "$(head -c 4 "$work/out.png" | tail -c 3)" = "PNG"
check "decode the png" 0 $RUN "$STEG" decode --carrier "$work/out.png"
expect "png text comes back exactly" test "$(cat "$work/stdout")" = "inside a png"
check "diff two pngs" 0 \
    $RUN "$STEG" diff --original "$FIXTURES/rgba.png" --encoded "$work/out.png" --map "$work/map.png"
expect "png diff found the header" grep -q "bits written      272$" "$work/stdout"
expect "the png map is a png" test "$(head -c 4 "$work/map.png" | tail -c 3)" = "PNG"
check "detect a png" 8 $RUN "$STEG" detect --carrier "$work/out.png"
expect "png detect found the header" grep -q "a valid steg header, 34 hidden bytes" "$work/stdout"
check "a png carrier written out as a bmp" 0 \
    $RUN "$STEG" encode --carrier "$FIXTURES/rgba.png" --text "now a bmp" --output "$work/from_png.BMP"
expect "the output is a bmp" test "$(head -c 2 "$work/from_png.BMP")" = "BM"
check "decode the converted bmp" 0 $RUN "$STEG" decode --carrier "$work/from_png.BMP"
expect "converted text comes back exactly" test "$(cat "$work/stdout")" = "now a bmp"
check "a bmp carrier written out as a png" 0 \
    $RUN "$STEG" encode --carrier "$work/carrier.bmp" --file "$work/secret.bin" --output "$work/from_bmp.png"
check "decode the converted png" 0 \
    $RUN "$STEG" decode --carrier "$work/from_bmp.png" --output "$work/from_png.bin"
expect "converted file is identical" cmp -s "$work/secret.bin" "$work/from_png.bin"
check "a 16 bit png is refused" 3 $RUN "$STEG" capacity --carrier "$FIXTURES/gray16.png"
expect "with a hint on converting it" grep -q "only 8 bit pngs are supported" "$work/stderr"
check "diff refuses a png against a bmp" 3 \
    $RUN "$STEG" diff --original "$FIXTURES/rgb.png" --encoded "$FIXTURES/normal.bmp"

if [ "$failures" -ne 0 ]; then
    echo "$failures cli checks failed"
    exit 1
fi

echo "all cli checks passed"
