#!/usr/bin/env bash
# Fills build-apple/expected/, the pictures the app's test target compares
# with (SAMPLES_TODO.md M7, rule 4; apple/CrGPUSamplesTests):
# - references/<Sample>/: each sample's reference/ folder, as it stands;
# - macos/<Sample>/<variant>.png: this Mac's capture of every variant, 300
#   frames, head-less through the same host calls (Tests/samples_all on
#   macos-metal, Debug), for the samples whose Mac capture already differs
#   from their reference.
#
#   apple/make-test-expected.sh
#
# Run by hand before the test target (it builds and runs the Mac's samples);
# plain bash 3.2.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
cd "$here/.."
export PATH="/opt/homebrew/bin:$PATH"
for sdk in "$HOME"/VulkanSDK/*/macOS/bin; do
	[ -d "$sdk" ] && export PATH="$sdk:$PATH"
done

out="build-apple/expected"
rm -rf "$out"
mkdir -p "$out/references" "$out/macos"
for reference in Samples/*/reference; do
	[ -d "$reference" ] || continue
	sample="$(basename "$(dirname "$reference")")"
	mkdir -p "$out/references/$sample"
	cp "$reference"/*.png "$out/references/$sample/" 2> /dev/null || true
	[ -f "$reference/tolerance.txt" ] && cp "$reference/tolerance.txt" "$out/references/$sample/"
done

if [ ! -f build-macos-metal/CMakeCache.txt ]; then
	cmake --preset macos-metal > /dev/null
fi
cmake --build --preset macos-metal-debug --target samples_all > /dev/null
build-macos-metal/Tests/Debug/samples_all --frames 300 --capture-dir "$out/macos"
echo "build-apple/expected: references and the Mac's captures (crgpusamples $(git rev-parse --short HEAD))"
