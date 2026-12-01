#!/usr/bin/env bash
# imgcmp's tests: the comparisons and every refusal, its inputs written by
# Tools/pngcheck.py (Python's zlib, independent of the framework's writer).
# Run it on the build to test, the ASan build above all:
#   Tools/imgcmp_test.sh build-linux-vulkan-asan/Tools/Debug/imgcmp
set -euo pipefail
imgcmp="$(realpath "${1:?usage: imgcmp_test.sh <path to imgcmp>}")"
cd "$(dirname "$0")"
work="$(mktemp -d)"
trap 'rm -f -- "${work:?}"/*.png "${work:?}"/*.txt; rmdir -- "${work:?}"' EXIT
export ASAN_OPTIONS="halt_on_error=1:detect_stack_use_after_return=1"
export UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1"

failures=0
# expect <exit code> <name> <imgcmp arguments...>
expect() {
	local want="$1" name="$2"
	shift 2
	local got=0
	"$imgcmp" "$@" > "$work/out.txt" 2>&1 || got=$?
	if [ "$got" -eq "$want" ]; then
		echo "ok   $name (exit $got): $(head -c 200 "$work/out.txt" | tr '\n' ' ')"
	else
		echo "FAIL $name: exit $got, expected $want: $(cat "$work/out.txt")"
		failures=$((failures + 1))
	fi
}

py() { python3 -I pngcheck.py "$@"; }

# 1280x720 = 921,600 pixels; 0.1% of them is 921.6.
py write "$work/base.png" 1280 720 40 80 120
py edit "$work/base.png" "$work/off3.png" 10 10 1 1 3
py edit "$work/base.png" "$work/block921_100.png" 0 0 921 1 100
py edit "$work/base.png" "$work/block921_10.png" 0 0 921 1 10
py edit "$work/base.png" "$work/block923_10.png" 0 0 923 1 10
py write "$work/small.png" 640 480 40 80 120

expect 0 "identical images" "$work/base.png" "$work/base.png"
expect 0 "one pixel off by 3" "$work/base.png" "$work/off3.png"
expect 1 "a 921-pixel block off by 100 (the hard maximum)" "$work/base.png" "$work/block921_100.png"
expect 0 "a 921-pixel block off by 10 (0.0999%, under the share)" "$work/base.png" "$work/block921_10.png"
expect 1 "a 923-pixel block off by 10 (0.1001%, over the share)" "$work/base.png" "$work/block923_10.png"
expect 1 "a size mismatch" "$work/base.png" "$work/small.png"
printf 'threshold 2\nshare_percent 0.2 # a comment\nmax 120\n' > "$work/tolerance.txt"
expect 0 "a tolerance file raising the share and the maximum" --tolerance "$work/tolerance.txt" "$work/base.png" "$work/block923_10.png"
printf 'share 0.2\n' > "$work/bad_tolerance.txt"
expect 2 "a tolerance file with an unknown key" --tolerance "$work/bad_tolerance.txt" "$work/base.png" "$work/base.png"

# Bad inputs, each made from a good small PNG with Python, byte by byte.
py write "$work/good.png" 7 5 1 2 3
python3 -I - "$work" <<'PY'
import struct, sys, zlib
work = sys.argv[1]
good = open(work + "/good.png", "rb").read()
def chunk(kind, body):
    return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
def save(name, data):
    open(work + "/" + name, "wb").write(data)
sig, ihdr_chunk = good[:8], good[8:33]
idat_len, = struct.unpack(">I", good[33:37])
idat_body = good[41:41 + idat_len]
iend = chunk(b"IEND", b"")
# A bad CRC: IHDR's last byte flipped.
bad = bytearray(good); bad[32] ^= 0xFF; save("bad_crc.png", bytes(bad))
# LEN and NLEN disagree in the first stored block (zlib header is 2 bytes).
body = bytearray(idat_body); body[5] ^= 0x01
save("len_nlen.png", sig + ihdr_chunk + chunk(b"IDAT", bytes(body)) + iend)
# An oversized IHDR: 20000 x 20000.
ihdr = struct.pack(">IIBBBBB", 20000, 20000, 8, 6, 0, 0, 0)
save("oversized.png", sig + chunk(b"IHDR", ihdr) + good[33:])
# 2^32-1 square, whose bytes overflow 32 bits.
ihdr = struct.pack(">IIBBBBB", 0xFFFFFFFF, 0xFFFFFFFF, 8, 6, 0, 0, 0)
save("huge.png", sig + chunk(b"IHDR", ihdr) + good[33:])
# Not RGBA: colour type 2 (RGB).
ihdr = struct.pack(">IIBBBBB", 7, 5, 8, 2, 0, 0, 0)
save("rgb.png", sig + chunk(b"IHDR", ihdr) + good[33:])
# Interlaced.
ihdr = struct.pack(">IIBBBBB", 7, 5, 8, 6, 0, 0, 1)
save("interlaced.png", sig + chunk(b"IHDR", ihdr) + good[33:])
# Truncated: cut in the middle of IDAT, and a chunk length past the end.
save("truncated.png", good[:50])
bad = bytearray(good); bad[33:37] = struct.pack(">I", 0x7FFFFFF0); save("length_past_end.png", bytes(bad))
# A compressed (fixed Huffman) block, which the writer never makes.
raw = zlib.decompress(idat_body)
save("compressed.png", sig + ihdr_chunk + chunk(b"IDAT", zlib.compress(raw, 9)) + iend)
# A bad Adler-32.
body = bytearray(idat_body); body[-1] ^= 0xFF
save("adler.png", sig + ihdr_chunk + chunk(b"IDAT", bytes(body)) + iend)
# An unknown chunk, and no signature.
save("unknown_chunk.png", sig + ihdr_chunk + chunk(b"tEXt", b"k\x00v") + good[33:])
save("no_signature.png", b"GIF89a" + good[6:])
save("empty.png", b"")
PY
for bad in bad_crc len_nlen oversized huge rgb interlaced truncated length_past_end compressed adler unknown_chunk no_signature empty; do
	expect 2 "refuses $bad" "$work/good.png" "$work/$bad.png"
done
expect 2 "refuses a missing file" "$work/good.png" "$work/none.png"
expect 2 "refuses a third path" "$work/good.png" "$work/good.png" "$work/good.png"

if [ "$failures" -ne 0 ]; then
	echo "imgcmp_test.sh: $failures failed"
	exit 1
fi
echo "imgcmp_test.sh: every case as expected"
