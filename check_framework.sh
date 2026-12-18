#!/usr/bin/env bash
# Fails when a sample's copy of the framework differs from Framework/: a
# copy changed by hand, one missing, or a file in a sample's Framework/
# that Framework/files.txt doesn't list. Also fails on a sample listed in
# Framework/samples.txt with no Framework/ folder, or a sample with one that
# isn't listed. ./sync_framework.sh writes the copies.
#
# And SAMPLES_TODO.md M7's rule 1 (card S122): no Samples/*/main.c names its
# host. Each fails that names TARGET_OS, UIKit, CoreMotion, SDL (SDL_, SDLK_,
# SDLCALL, an SDL header), a touch or a gyro symbol: the framework's own
# names stand in for each (sample_framework.h), so an app drives every
# sample unchanged.
set -euo pipefail
cd "$(dirname "$0")"

files=()
while IFS= read -r line; do files+=("$line"); done < <(grep -v '^[[:space:]]*\(#\|$\)' Framework/files.txt)
samples=()
while IFS= read -r line; do samples+=("$line"); done < <(grep -v '^[[:space:]]*\(#\|$\)' Framework/samples.txt)

failed=0
for file in "${files[@]}"; do
	if [ ! -f "Framework/$file" ]; then
		echo "Framework/files.txt lists $file, which Framework/ doesn't have" >&2
		failed=1
	fi
done

for sample in "${samples[@]}"; do
	if [[ ! "$sample" =~ ^[A-Za-z0-9_]+$ ]] || [ ! -d "Samples/$sample" ]; then
		echo "Framework/samples.txt: $sample: not a folder under Samples/" >&2
		failed=1
		continue
	fi
	for file in "${files[@]}"; do
		copy="Samples/$sample/Framework/$file"
		if [ ! -f "$copy" ]; then
			echo "$copy: missing (./sync_framework.sh $sample)" >&2
			failed=1
		elif ! cmp -s "Framework/$file" "$copy"; then
			echo "$copy: differs from Framework/$file (a copy is never edited in place)" >&2
			failed=1
		fi
	done
	for copy in "Samples/$sample/Framework/"*; do
		[ -e "$copy" ] || continue
		name="$(basename "$copy")"
		if ! printf '%s\n' "${files[@]}" | grep -qxF "$name"; then
			echo "$copy: an extra file Framework/files.txt doesn't list" >&2
			failed=1
		fi
	done
done

for dir in Samples/*/Framework; do
	[ -d "$dir" ] || continue
	sample="$(basename "$(dirname "$dir")")"
	if ! printf '%s\n' "${samples[@]}" | grep -qxF "$sample"; then
		echo "Samples/$sample has a Framework/ but isn't in Framework/samples.txt" >&2
		failed=1
	fi
done

# Rule 1: a sample never names its host. Whole words; comments count too.
# A touch is named by a symbol (UITouch, touchesBegan, a touch_ or _touch
# name), not by "touches" in English.
host_names='TARGET_OS[A-Za-z0-9_]*|UIKit|CoreMotion|SDL_[A-Za-z0-9_]*|SDLK_[A-Za-z0-9_]*|SDLCALL|SDL3|UITouch[A-Za-z]*|touches(Began|Moved|Ended|Cancelled)[A-Za-z:]*|[A-Za-z0-9_]*_touch[A-Za-z0-9_]*|touch_[A-Za-z0-9_]*|CMMotion[A-Za-z]*|CMAttitude[A-Za-z]*|[A-Za-z0-9_]*[Gg]yro[A-Za-z0-9_]*'
for main in Samples/*/main.c; do
	if found="$(grep -nwE "$host_names" "$main")"; then
		while IFS= read -r line; do
			echo "$main:$line: names its host (SAMPLES_TODO.md M7, rule 1): use the framework's name" >&2
		done <<< "$found"
		failed=1
	fi
done

if [ "$failed" -ne 0 ]; then
	exit 1
fi
echo "check_framework.sh: ${#samples[@]} samples, ${#files[@]} files each, every copy identical; no main.c names its host"
